# SPDX-License-Identifier: GPL-3.0-or-later
"""List / verify / extract the packages of a .nup (Switch 2 package).

Layout (per github.com/a55uka/nup): 0x80 superblock, TOC (package 0x40, dir 0x18, file 0x50,
u32 children, string pool), absolute file extents.

    package record (0x40 B): +0x00 u32 title-id low, +0x04 u32 title-id high,
        +0x08 u32 ROOT dir (its children are `exefs/` and/or `romfs/`), +0x0c u32 control dir,
        +0x10 u32 romfs dir, +0x14 u32 version, +0x18 u8 kind (0 = base, 2 = add-on content)
    file record (0x50 B): +0x00 u32 name offset, +0x04 u32 name length (into the string pool),
        +0x08 u64 size (decompressed), +0x10 u64 file offset, +0x18 u64 stored (compressed) size,
        +0x20 32 B SHA-256 of the DECOMPRESSED content, +0x40 u8 codec (0 = stored, 1 = zstd)

NOTE: the exefs lives under the ROOT dir (+0x08), not under the romfs dir (+0x10). Reading +0x10
only is what made an earlier pass report that the nup carried no exefs at all.

    python tools\\analysis\\nup_extract.py --nup FILE --list
    python tools\\analysis\\nup_extract.py --nup FILE --files 0
    python tools\\analysis\\nup_extract.py --nup FILE --verify [--pkg 7] [--only bf2.]
    python tools\\analysis\\nup_extract.py --nup FILE --pkg 0 --part exefs --out DIR
    python tools\\analysis\\nup_extract.py --nup FILE --pkg 7 --out DIR [--only bf2.arh] [--max-gb N]

--verify checks every extent (offset + stored inside the file) and every SHA-256, so a truncated
or bit-rotted archive is caught before the game is blamed. zstandard is imported only where it is
needed, so --list and --files work on a machine without it.
"""
import os
import sys

# Run as a script, this folder is first on sys.path and its dis.py hides the standard library's, which argparse itself
# ends up importing from Python 3.14 on.
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:] = [p for p in sys.path if os.path.abspath(p or '.') != HERE]

import argparse
import hashlib
import json
import struct
import time

CHUNK = 8 << 20


def load(path):
    f = open(path, "rb")
    sb = f.read(0x80)
    if sb[:4] != b"NUP\x01":
        sys.exit("not a .nup: %r" % sb[:4])
    toc_off, toc_size = struct.unpack_from("<QQ", sb, 0x08)
    f.seek(toc_off)
    t = f.read(toc_size)
    if t[:4] != b"TOC\x01":
        sys.exit("bad TOC")
    pkgs = struct.unpack_from("<I", t, 4)[0]
    dirs, files = struct.unpack_from("<QQ", t, 8)
    pool_at, pool_n = struct.unpack_from("<QQ", t, 0x18)
    dir_at = 0x30 + 0x40 * pkgs
    file_at = dir_at + 0x18 * dirs
    child_at = file_at + 0x50 * files
    return dict(f=f, t=t, pkgs=pkgs, dirs=dirs, files=files, pool_at=pool_at, dir_at=dir_at,
                file_at=file_at, child_at=child_at)


def name(m, rec):
    off, ln = struct.unpack_from("<II", m["t"], rec)
    return m["t"][m["pool_at"] + off: m["pool_at"] + off + ln].decode("utf-8", "replace")


def kids(m, d):
    rec = m['dir_at'] + 0x18 * d
    first, cnt = struct.unpack_from("<II", m["t"], rec + 8)
    return [struct.unpack_from("<I", m["t"], m["child_at"] + 4 * s)[0] for s in range(first, first + cnt)]


def pkg_rec(m, i):
    r = 0x30 + 0x40 * i
    lo, hi, root, ctl, rom, ver = struct.unpack_from("<IIIIII", m["t"], r)
    return dict(lo=lo, hi=hi, root=root, ctl=ctl, romfs=rom, ver=ver, kind=m["t"][r + 0x18])


def subdir(m, root, want):
    """Index of the child dir of `root` whose name is `want`, or None."""
    if root == 0xFFFFFFFF:
        return None
    for k in kids(m, root):
        if k < m['dirs'] and name(m, m['dir_at'] + 0x18 * k) == want:
            return k
    return None


def start_dir(m, i, part):
    rec = pkg_rec(m, i)
    if part == 'root':
        return rec['root']
    if part == 'exefs':
        d = subdir(m, rec['root'], 'exefs')
        return d if d is not None or rec['ctl'] == 0xFFFFFFFF else rec['ctl']
    return subdir(m, rec['root'], 'romfs') if rec['romfs'] == 0xFFFFFFFF else rec['romfs']


def walk(m, d, prefix, out, only):
    for k in kids(m, d):
        if k < m['dirs']:
            sub = prefix + name(m, m['dir_at'] + 0x18 * k) + '/'
            if only and not (sub.startswith(only) or only.startswith(sub)):
                continue
            walk(m, k, sub, out, only)
        else:
            fr = m['file_at'] + 0x50 * (k - m['dirs'])
            p = prefix + name(m, fr)
            if only and not p.startswith(only):
                continue
            size, off, stored = struct.unpack_from("<QQQ", m["t"], fr + 8)
            codec = m["t"][fr + 0x40]
            digest = m["t"][fr + 0x20:fr + 0x40]
            out.append((p, size, off, codec, stored, digest))


KIND_BASE, KIND_UPDATE, KIND_ADDON = 0, 1, 2
# The Switch 2 Edition Upgrade Pack. Where a package holds it, its romfs is the game's, not add-on content.
UPGRADE_PACK = '0100e95004039062'


def files_of(m, i, part):
    """The files of one part of a package, as walk() lists them; empty when it has no such part."""
    d = start_dir(m, i, part)
    out = []
    if d is not None and d < m['dirs']:
        walk(m, d, "", out, '')
    return out


def build_id(m, i):
    """The build id in the header of the package's exefs/main ('' when it has none)."""
    for p, size, off, codec, stored, _ in files_of(m, i, 'exefs'):
        if p == 'main':
            head = next(content(m['f'], off, codec, stored if codec == 1 else size), b'')[:0x60]
            return head[0x40:0x60].hex().upper().rstrip('0') if head[:4] == b'NSO0' else ''
    return ''


def plan(m, want=''):
    """Which packages make the installed game, chosen as the Windows launcher does (launcher/src-tauri/src/dump.rs):
    the exefs of the supported build, else of the newest update, else of the base; its romfs, else the base's; every
    add-on's romfs, under its title id."""
    recs = [pkg_rec(m, i) for i in range(m['pkgs'])]
    tid = ['%08x%08x' % (r['hi'], r['lo']) for r in recs]
    games = [i for i, r in enumerate(recs) if r['kind'] in (KIND_BASE, KIND_UPDATE) and files_of(m, i, 'exefs')]
    games.sort(key=lambda i: (recs[i]['kind'] != KIND_UPDATE, -recs[i]['ver'], i))
    if not games:
        sys.exit('no package of this .nup has an exefs')

    def has_game_data(i):
        return any(f[0] == 'bf2.ard' for f in files_of(m, i, 'romfs'))

    supported = [i for i in games if want and build_id(m, i) and want.startswith(build_id(m, i)[:32])]
    exefs = (supported or games)[0]
    upgrade = [i for i, r in enumerate(recs) if tid[i] == UPGRADE_PACK and has_game_data(i)]
    bases = [i for i in games if recs[i]['kind'] == KIND_BASE]
    romfs = next((i for i in upgrade + [exefs] + bases if has_game_data(i)), exefs)
    dlc = [[i, tid[i]] for i, r in enumerate(recs)
           if r['kind'] == KIND_ADDON and tid[i] != UPGRADE_PACK and files_of(m, i, 'romfs')]
    return {'exefs': exefs, 'romfs': romfs, 'dlc': dlc}


class Extent:
    """The next `left` bytes of a file, as a stream the zstd reader can pull from."""

    def __init__(self, f, left):
        self.f, self.left = f, left

    def read(self, n=-1):
        if n < 0 or n > self.left:
            n = self.left
        b = self.f.read(n)
        self.left -= len(b)
        return b


def content(f, off, codec, stored):
    """The decompressed content of a file record, in blocks of at most CHUNK bytes.

    Never in one piece: single files of a game are several GB, compressed and plain together more than a 16 GB machine
    has free."""
    f.seek(off)
    source = Extent(f, stored)
    if codec == 1:
        import zstandard
        # a frame written with a long window needs it allowed here; memory follows the frame's own window
        source = zstandard.ZstdDecompressor(max_window_size=1 << 31).stream_reader(source)
    while True:
        b = source.read(CHUNK)
        if not b:
            return
        yield b


def verify_file(f, size, off, codec, stored, digest):
    """(ok, note): extent, then the SHA-256 of the decompressed content."""
    total = os.fstat(f.fileno()).st_size
    if off + stored > total:
        return False, "extent runs past the end (%d + %d > %d)" % (off, stored, total)
    if codec not in (0, 1):
        return False, "unknown codec %d" % codec
    if codec == 0 and stored != size:
        return False, "stored %d != size %d for a stored record" % (stored, size)
    h = hashlib.sha256()
    got = 0
    try:
        for b in content(f, off, codec, stored):
            h.update(b)
            got += len(b)
    except Exception as e:
        return False, "zstd: %s" % e
    if size and got != size:
        return False, "%s %d != size %d" % ("inflated" if codec else "read", got, size)
    got = h.digest()
    return (got == digest), ("ok" if got == digest else "sha256 %s != %s" % (got.hex()[:16], digest.hex()[:16]))


class Progress:
    """"@extract <part> <bytes done> <bytes in all>" lines for a front end, one each time the percentage moves."""

    def __init__(self, part, total, on):
        self.part, self.total, self.on = part, total, on
        self.done, self.shown = 0, -1

    def add(self, n):
        self.done += n
        percent = self.done * 100 // self.total if self.total else 100
        if self.on and percent != self.shown:
            self.shown = percent
            print("@extract %s %d %d" % (self.part, self.done, self.total), flush=True)


def extract_file(f, dst, size, off, codec, stored, digest, wrote=lambda n: None):
    """Write one file record to dst. It gets that name only when complete and verified, so an interrupted run never
    leaves a file that looks finished."""
    part = dst + '.part'
    h = hashlib.sha256()
    got = 0
    try:
        with open(part, 'wb') as g:
            for b in content(f, off, codec, stored if codec == 1 else size):
                h.update(b)
                g.write(b)
                got += len(b)
                wrote(len(b))
        if size and got != size:
            raise ValueError("size mismatch: %d != %d" % (got, size))
        if h.digest() != digest:
            raise ValueError("sha256 mismatch")
    except BaseException:
        if os.path.exists(part):
            os.remove(part)
        raise
    os.replace(part, dst)


def unpack(f, records, progress, max_gb=0.0):
    """Extract (folder, file record) pairs, skipping the files already there; returns the bytes done."""
    done = 0
    progress.add(0)
    for folder, (p, size, off, codec, stored, digest) in records:
        dst = os.path.join(folder, p.replace('/', os.sep))
        if os.path.exists(dst) and os.path.getsize(dst) == size:
            done += size
            progress.add(size)
            continue
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        try:
            extract_file(f, dst, size, off, codec, stored, digest, progress.add)
        except Exception as e:
            sys.exit("%s: %s" % (p, e))
        done += size
        if max_gb and done >= max_gb * 1e9:
            print("  stop at %.2f GB (--max-gb)" % (done / 1e9))
            break
    return done


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--nup', required=True)
    ap.add_argument('--pkg', type=int, default=-1)
    ap.add_argument('--part', choices=['romfs', 'exefs', 'root'], default='romfs')
    ap.add_argument('--out')
    ap.add_argument('--only', default='')
    ap.add_argument('--list', action='store_true')
    ap.add_argument('--files', type=int, default=None, metavar='PKG')
    ap.add_argument('--verify', action='store_true')
    ap.add_argument('--max-gb', type=float, default=0.0)
    ap.add_argument('--progress', action='store_true', help='report "@extract" lines while extracting')
    ap.add_argument('--plan', action='store_true', help='print as JSON which packages make the installed game')
    ap.add_argument('--build-id', default='', help='with --plan: the build of exefs/main the recomp supports')
    ap.add_argument('--dlc', metavar='DIR', help='extract every add-on to DIR/<title id>/romfs')
    a = ap.parse_args()
    m = load(a.nup)
    if a.plan:
        print(json.dumps(plan(m, a.build_id)))
        return 0
    if a.dlc:
        addons = plan(m)['dlc']
        records = []
        for i, tid in addons:
            records += [(os.path.join(a.dlc, tid, 'romfs'), f) for f in files_of(m, i, 'romfs')]
        total = sum(f[1] for _, f in records)
        print("%d add-on(s): %d files, %.2f GB -> %s" % (len(addons), len(records), total / 1e9, a.dlc))
        unpack(m['f'], records, Progress('dlc', total, a.progress))
        return 0
    if a.list or (a.pkg < 0 and not a.verify and a.files is None):
        print("%-4s %-5s %-14s %-14s %8s %10s %10s" % ("pkg", "kind", "title id", "dirs", "files", "GB", "version"))
        for i in range(m['pkgs']):
            r = pkg_rec(m, i)
            out = []
            if r['root'] != 0xFFFFFFFF:
                walk(m, r["root"], "", out, a.only)
            has = []
            for part in ('exefs', 'romfs'):
                if subdir(m, r['root'], part) is not None:
                    has.append(part)
            tid = "%016X" % ((r["hi"] << 32) | r["lo"])
            print("%-4d %-5d %-14s %-14s %8d %10.2f %10d" % (i, r["kind"], tid, "+".join(has) or "-", len(out),
                  sum(s for _, s, _, _, _, _ in out) / 1e9, r['ver']))
        return 0
    if a.files is not None:
        d = start_dir(m, a.files, a.part)
        if d is None:
            sys.exit("pkg %d has no %s" % (a.files, a.part))
        out = []
        walk(m, d, "", out, a.only)
        for p, s, o, c, st, dg in sorted(out, key=lambda r: -r[1]):
            print("%-70s %14d off 0x%-12x codec %d stored %d" % (p, s, o, c, st))
        print("-- %d file(s), %.2f GB" % (len(out), sum(s for _, s, _, _, _, _ in out) / 1e9))
        return 0
    if a.verify:
        targets = range(m['pkgs']) if a.pkg < 0 else [a.pkg]
        bad = 0
        for i in targets:
            r = pkg_rec(m, i)
            if r['root'] == 0xFFFFFFFF:
                continue
            out = []
            walk(m, r["root"], "", out, a.only)
            t0 = time.time()
            ok = 0
            gb = 0.0
            for p, s, o, c, st, dg in out:
                good, note = verify_file(m['f'], s, o, c, st, dg)
                gb += st / 1e9
                if good:
                    ok += 1
                else:
                    bad += 1
                    print("  FAIL pkg %d %s: %s" % (i, p, note))
            print("pkg %d (kind %d, ver %d): %d/%d ok, %.2f GB read, %.1f s"
                  % (i, r['kind'], r['ver'], ok, len(out), gb, time.time() - t0))
        return 1 if bad else 0
    d = start_dir(m, a.pkg, a.part)
    if d is None or not a.out:
        sys.exit("package %d has no %s, or no --out" % (a.pkg, a.part))
    out = []
    walk(m, d, "", out, a.only)
    total = sum(s for _, s, _, _, _, _ in out)
    print("pkg %d %s: %d files, %.2f GB -> %s" % (a.pkg, a.part, len(out), total / 1e9, a.out))
    t0 = time.time()
    done = unpack(m['f'], [(a.out, rec) for rec in out], Progress(a.part, total, a.progress), a.max_gb)
    print("done %.2f GB in %.1f s" % (done / 1e9, time.time() - t0))
    return 0


if __name__ == '__main__':
    sys.exit(main())
