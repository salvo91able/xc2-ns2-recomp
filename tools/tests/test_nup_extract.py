# SPDX-License-Identifier: GPL-3.0-or-later
"""nup_extract.py on a made-up package: same bytes out, in blocks, and nothing half-written left behind."""
import hashlib
import importlib.util
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

TOOL = Path(__file__).resolve().parents[1] / "analysis" / "nup_extract.py"
HAS_ZSTD = importlib.util.find_spec("zstandard") is not None


def load_tool():
    spec = importlib.util.spec_from_file_location("nup_extract", TOOL)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def make_nup(path, files):
    """One package with romfs/<name> for every (name, plain, stored, codec)."""
    pool = bytearray()

    def name_of(text):
        at = len(pool)
        pool.extend(text.encode())
        return at, len(text)

    dirs = [(name_of(""), [1]), (name_of("romfs"), [2 + i for i in range(len(files))])]
    dir_at = 0x30 + 0x40
    file_at = dir_at + 0x18 * len(dirs)
    child_at = file_at + 0x50 * len(files)
    children = [k for _, kids in dirs for k in kids]
    pool_at = child_at + 4 * len(children)

    data = bytearray()
    records = bytearray()
    for file_name, plain, stored, codec in files:
        name_off, name_len = name_of(file_name)
        rec = bytearray(0x50)
        struct.pack_into("<IIQQQ", rec, 0, name_off, name_len, len(plain), 0x80 + len(data), len(stored))
        rec[0x20:0x40] = hashlib.sha256(plain).digest()
        rec[0x40] = codec
        records += rec
        data += stored

    toc = bytearray(pool_at)
    struct.pack_into("<4sIQQQQ", toc, 0, b"TOC\x01", 1, len(dirs), len(files), pool_at, len(pool))
    struct.pack_into("<IIIIII", toc, 0x30, 1, 0, 0, 0xFFFFFFFF, 0xFFFFFFFF, 0)
    first = 0
    for i, ((name_off, name_len), kids) in enumerate(dirs):
        struct.pack_into("<IIII", toc, dir_at + 0x18 * i, name_off, name_len, first, len(kids))
        first += len(kids)
    toc[file_at:child_at] = records
    struct.pack_into("<%dI" % len(children), toc, child_at, *children)
    toc += pool

    head = bytearray(0x80)
    head[0:4] = b"NUP\x01"
    struct.pack_into("<QQ", head, 0x08, 0x80 + len(data), len(toc))
    path.write_bytes(bytes(head) + bytes(data) + bytes(toc))


class NupExtractTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.dir = Path(self.tmp.name)
        self.nup = self.dir / "game.nup"
        self.out = self.dir / "out"

    def run_tool(self, *extra):
        return subprocess.run([sys.executable, str(TOOL), "--nup", str(self.nup), *extra],
                              capture_output=True, text=True)

    def extract(self):
        return self.run_tool("--pkg", "0", "--part", "romfs", "--out", str(self.out))

    def test_stored_file(self):
        plain = bytes(range(256)) * 4096
        make_nup(self.nup, [("a.bin", plain, plain, 0)])
        done = self.extract()
        self.assertEqual(done.returncode, 0, done.stderr)
        self.assertEqual((self.out / "a.bin").read_bytes(), plain)
        self.assertEqual(self.run_tool("--verify").returncode, 0)

    def test_wrong_hash_leaves_no_file(self):
        make_nup(self.nup, [("a.bin", b"x" * 1000, b"y" * 1000, 0)])
        done = self.extract()
        self.assertNotEqual(done.returncode, 0)
        self.assertIn("sha256 mismatch", done.stderr)
        self.assertEqual(list(self.out.iterdir()), [])
        self.assertNotEqual(self.run_tool("--verify").returncode, 0)

    def test_progress_lines(self):
        files = [("a.bin", b"a" * 700, b"a" * 700, 0), ("b.bin", b"b" * 300, b"b" * 300, 0)]
        make_nup(self.nup, files)
        args = ("--pkg", "0", "--part", "romfs", "--out", str(self.out), "--progress")
        lines = [x for x in self.run_tool(*args).stdout.splitlines() if x.startswith("@")]
        self.assertEqual(lines, ["@packages 0", "@extract romfs 0 1000", "@extract romfs 700 1000",
                                 "@extract romfs 1000 1000"])
        # a second run finds everything there and still ends at 100 %
        self.assertEqual(self.run_tool(*args).stdout.splitlines()[-2], "@extract romfs 1000 1000")
        self.assertNotIn("@", self.run_tool(*args[:-1]).stdout)

    @unittest.skipUnless(HAS_ZSTD, "zstandard is not installed")
    def test_compressed_file_comes_out_in_blocks(self):
        import zstandard
        tool = load_tool()
        plain = bytes(3 << 20) + bytes(range(256)) * 5000
        stored = zstandard.ZstdCompressor(level=19).compress(plain)
        make_nup(self.nup, [("big.ard", plain, stored, 1)])
        done = self.extract()
        self.assertEqual(done.returncode, 0, done.stderr)
        self.assertEqual((self.out / "big.ard").read_bytes(), plain)
        self.assertEqual(self.run_tool("--verify").returncode, 0)
        tool.CHUNK = 1 << 16
        with open(self.nup, "rb") as f:
            blocks = list(tool.content(f, 0x80, 1, len(stored)))
        self.assertLessEqual(max(map(len, blocks)), 1 << 16)
        self.assertEqual(b"".join(blocks), plain)

    @unittest.skipUnless(HAS_ZSTD, "zstandard is not installed")
    def test_truncated_frame_leaves_no_file(self):
        import zstandard
        plain = bytes(range(256)) * 5000
        stored = zstandard.ZstdCompressor().compress(plain)
        make_nup(self.nup, [("a.bin", plain, stored[:len(stored) // 2], 1)])
        self.assertNotEqual(self.extract().returncode, 0)
        self.assertEqual(list(self.out.iterdir()), [])


if __name__ == "__main__":
    unittest.main()
