# SPDX-License-Identifier: GPL-3.0-or-later
"""nup_extract.py on a made-up package: same bytes out, in blocks, and nothing half-written left behind."""
import hashlib
import importlib.util
import json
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
    """One base package with romfs/<name> for every (name, plain, stored, codec)."""
    make_packages(path, [{"romfs": files}])


def make_packages(path, packages):
    """Each package: kind (0 base, 1 update, 2 add-on), tid, ver, and lists of files under exefs/ and romfs/."""
    pool = bytearray()

    def name_of(text):
        at = len(pool)
        pool.extend(text.encode())
        return at, len(text)

    dirs, files, roots = [], [], []   # dirs: [name, children]; a child is ("dir", i) or ("file", i)
    for package in packages:
        root = len(dirs)
        dirs.append([name_of(""), []])
        roots.append(root)
        for part in ("exefs", "romfs"):
            if part not in package:
                continue
            dirs[root][1].append(("dir", len(dirs)))
            dirs.append([name_of(part), [("file", len(files) + i) for i in range(len(package[part]))]])
            files += package[part]

    children = [i if kind == "dir" else len(dirs) + i for _, kids in dirs for kind, i in kids]
    dir_at = 0x30 + 0x40 * len(packages)
    file_at = dir_at + 0x18 * len(dirs)
    child_at = file_at + 0x50 * len(files)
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
    struct.pack_into("<4sIQQQQ", toc, 0, b"TOC\x01", len(packages), len(dirs), len(files), pool_at, len(pool))
    for i, (package, root) in enumerate(zip(packages, roots)):
        tid = package.get("tid", 0x0100E95004038000)
        struct.pack_into("<IIIIII", toc, 0x30 + 0x40 * i, tid & 0xFFFFFFFF, tid >> 32, root, 0xFFFFFFFF, 0xFFFFFFFF,
                         package.get("ver", 0))
        toc[0x30 + 0x40 * i + 0x18] = package.get("kind", 0)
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


def stored_file(name, content):
    return (name, content, content, 0)


def nso(build_id):
    head = bytearray(0x100)
    head[0:4] = b"NSO0"
    head[0x40:0x40 + len(build_id) // 2] = bytes.fromhex(build_id)
    return bytes(head)


WANTED = "8BEF68ED1EEBC24BF7278040E63B83F6E417E2E2"
DLC_ID, UPGRADE_ID = 0x0100E95004039001, 0x0100E95004039062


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
        self.assertEqual(lines, ["@extract romfs 0 1000", "@extract romfs 700 1000", "@extract romfs 1000 1000"])
        # a second run finds everything there and still ends at 100 %
        self.assertEqual(self.run_tool(*args).stdout.splitlines()[-2], "@extract romfs 1000 1000")
        self.assertNotIn("@", self.run_tool(*args[:-1]).stdout)

    def plan(self, packages):
        make_packages(self.nup, packages)
        done = self.run_tool("--plan", "--build-id", WANTED)
        self.assertEqual(done.returncode, 0, done.stderr)
        return json.loads(done.stdout)

    def test_plan_takes_the_add_ons(self):
        base = {"exefs": [stored_file("main", nso(WANTED))], "romfs": [stored_file("bf2.ard", b"base")]}
        dlc = {"kind": 2, "tid": DLC_ID, "romfs": [stored_file("torna.ard", b"torna")]}
        self.assertEqual(self.plan([base, dlc]), {"exefs": 0, "romfs": 0, "dlc": [[1, "0100e95004039001"]]})
        done = self.run_tool("--dlc", str(self.out), "--progress")
        self.assertEqual(done.returncode, 0, done.stderr)
        self.assertEqual((self.out / "0100e95004039001" / "romfs" / "torna.ard").read_bytes(), b"torna")
        self.assertIn("@extract dlc 5 5", done.stdout)

    def test_plan_prefers_the_supported_update(self):
        base = {"exefs": [stored_file("main", nso("11" * 20))], "romfs": [stored_file("bf2.ard", b"base")]}
        good = {"kind": 1, "ver": 1, "exefs": [stored_file("main", nso(WANTED))]}
        newer = {"kind": 1, "ver": 2, "exefs": [stored_file("main", nso("22" * 20))]}
        self.assertEqual(self.plan([base, good, newer]), {"exefs": 1, "romfs": 0, "dlc": []})
        # without the supported build anywhere, the newest update
        self.assertEqual(self.plan([base, newer])["exefs"], 1)

    def test_plan_takes_the_romfs_of_the_upgrade_pack(self):
        base = {"exefs": [stored_file("main", nso(WANTED))], "romfs": [stored_file("bf2.ard", b"old")]}
        upgrade = {"kind": 2, "tid": UPGRADE_ID, "romfs": [stored_file("bf2.ard", b"new")]}
        self.assertEqual(self.plan([base, upgrade]), {"exefs": 0, "romfs": 1, "dlc": []})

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
