#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Build the game natively on Linux from your own ExeFS dump: lift the seven modules with nxrecomp, then compile and
link one executable (xc2/linux/CMakeLists.txt).

    python3 tools/linux/build_game.py --exefs /path/to/exefs [--out DIR] [--jobs N]

Needs clang, cmake, ninja and the Python packages capstone and lz4, plus nxrecomp in third_party/nxrecomp.
"""
import argparse
import hashlib
import importlib.util
import os
import shlex
import shutil
import subprocess
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
NX = REPO / 'third_party' / 'nxrecomp' / 'recomp'
ASTCENC_URL = 'https://github.com/ARM-software/astc-encoder.git'
ASTCENC_TAG = '5.7.0'
ASTCENC_COMMIT = 'baff485b0ff36d2f95d28961605106502c653966'
# Guest load addresses (recomp/games/xc2ns2/config.py). rtld goes first: it is the entry.
MODULES = (('rtld', 0x7700000000), ('main', 0x7100000000), ('subsdk0', 0x7600000000), ('subsdk1', 0x7640000000),
           ('subsdk2', 0x7680000000), ('subsdk3', 0x76C0000000), ('sdk', 0x7500000000))
# main's build id in the retail 3.0.1 ExeFS the hook sites were written for.
MAIN_BUILD_ID = '8BEF68ED1EEBC24BF7278040E63B83F6E417E2E2'
# the CMake FetchContent names a release package ships sources for, in third_party/deps/<name>
BUNDLED_DEPS = ('sdl3', 'vulkan_headers', 'volk', 'vma', 'imgui', 'zstd')


def die(message):
    print('error: ' + message, file=sys.stderr, flush=True)
    sys.exit(1)


def stage(message):
    print('==> ' + message, flush=True)


def default_out():
    base = os.environ.get('XDG_DATA_HOME') or str(Path.home() / '.local' / 'share')
    return Path(base) / 'xc2recomp'


def digest(paths):
    h = hashlib.sha256()
    for p in sorted(paths):
        h.update(p.name.encode())
        with open(p, 'rb') as f:
            for block in iter(lambda: f.read(1 << 20), b''):
                h.update(block)
    return h.hexdigest()


def check_requirements(args):
    for tool in ('clang', 'clang++', 'cmake', 'ninja'):
        if not shutil.which(tool):
            die(f'{tool} is not installed')
    for module in ('capstone', 'lz4'):
        if importlib.util.find_spec(module) is None:
            die(f'the Python package "{module}" is missing (Arch: python-{module})')
    if not (NX / 'nxrecomp' / '__main__.py').is_file():
        die(f'nxrecomp is not in {NX.parent}: run tools/linux/fetch_nxrecomp.py')
    for name, _ in MODULES:
        path = args.exefs / name
        if not path.is_file():
            die(f'missing module: {path}')
        with open(path, 'rb') as f:
            head = f.read(0x60)
        if head[:4] != b'NSO0':
            die(f'{path} is not an NSO module (is the dump decrypted and extracted?)')
        if name == 'main':
            build_id = head[0x40:0x60].hex().upper().rstrip('0')
            if not MAIN_BUILD_ID.startswith(build_id[:32]) or not build_id:
                print(f'warning: main has build id {build_id or "(none)"}, the hooks were written for {MAIN_BUILD_ID} '
                      '(retail 3.0.1): the game will probably not work with this dump', flush=True)


def lift(args, lift_dir):
    env = dict(os.environ, PYTHONPATH=str(NX))
    lifter = digest(p for p in (NX / 'nxrecomp').rglob('*.py'))
    for index, (name, base) in enumerate(MODULES, 1):
        source = args.exefs / name
        sites = args.sites / f'sites-{name}.txt' if args.sites else None
        inputs = [source] + ([sites] if sites and sites.is_file() else [])
        stamp = f'{base:#x} {lifter} {digest(inputs)}'
        out = lift_dir / name
        stamp_file = out / '.stamp'
        if stamp_file.is_file() and stamp_file.read_text() == stamp:
            stage(f'lift {index}/{len(MODULES)} {name}: up to date')
            continue
        stage(f'lift {index}/{len(MODULES)} {name}')
        shutil.rmtree(out, ignore_errors=True)
        command = [sys.executable, '-m', 'nxrecomp', 'lift', str(source), str(out), '--game', 'xc2ns2', '--name', name,
                   '--base', f'{base:#x}', '--jobs', str(args.jobs)]
        if len(inputs) > 1:
            command += ['--sites', str(sites)]
        if subprocess.run(command, cwd=NX, env=env).returncode:
            die(f'the lift of {name} failed')
        stamp_file.write_text(stamp)


def fetch_astcenc():
    """The one source of the ASTC -> BC7 transcoder that is not in the tree (tools/textures/THIRD_PARTY.md)."""
    dest = REPO / 'third_party' / 'fefw-recomp' / 'tools' / 'textures' / 'third_party' / 'astc-encoder'
    if (dest / 'Source' / 'astcenc.h').is_file():
        return
    stage(f'fetch astc-encoder {ASTCENC_TAG}')
    partial = dest.with_name(dest.name + '.partial')
    shutil.rmtree(partial, ignore_errors=True)
    partial.parent.mkdir(parents=True, exist_ok=True)
    clone = ['git', '-c', 'advice.detachedHead=false', 'clone', '--quiet', '--depth', '1', '--branch', ASTCENC_TAG,
             ASTCENC_URL, str(partial)]
    if subprocess.run(clone).returncode:
        die(f'astc-encoder could not be cloned: clone {ASTCENC_URL} (tag {ASTCENC_TAG}) into {dest}')
    head = subprocess.run(['git', '-C', str(partial), 'rev-parse', 'HEAD'], capture_output=True, text=True).stdout.strip()
    if head != ASTCENC_COMMIT:
        die(f'tag {ASTCENC_TAG} of astc-encoder is commit {head}, not the pinned {ASTCENC_COMMIT}')
    shutil.rmtree(dest, ignore_errors=True)
    partial.rename(dest)


def bundled_sources():
    """-DFETCHCONTENT_SOURCE_DIR_<NAME> for each source tree in third_party/deps, so that CMake downloads nothing."""
    root = REPO / 'third_party' / 'deps'
    return [f'-DFETCHCONTENT_SOURCE_DIR_{name.upper()}={root / name}' for name in BUNDLED_DEPS if (root / name).is_dir()]


def drop_stale_cache(build_dir):
    """CMake refuses a build folder configured from another copy of the project (an older release): start it again."""
    cache = build_dir / 'CMakeCache.txt'
    if not cache.is_file():
        return
    for line in cache.read_text(encoding='utf-8', errors='replace').splitlines():
        if line.startswith('CMAKE_HOME_DIRECTORY'):
            if Path(line.split('=', 1)[1]).resolve() != (REPO / 'xc2' / 'linux').resolve():
                stage('the build folder belongs to another copy of the project: starting it again')
                shutil.rmtree(build_dir)
            return


def build(args, lift_dir, build_dir):
    fetch_astcenc()
    drop_stale_cache(build_dir)
    stage('configure')
    command = ['cmake', '-S', str(REPO / 'xc2' / 'linux'), '-B', str(build_dir), '-G', 'Ninja',
               '-DCMAKE_BUILD_TYPE=Release', '-DCMAKE_C_COMPILER=clang', '-DCMAKE_CXX_COMPILER=clang++',
               f'-DXC2_LIFT_DIR={lift_dir}', f'-DXC2_CPU={args.cpu}']
    command += bundled_sources() + shlex.split(os.environ.get('XC2_CMAKE_ARGS', '')) + args.cmake
    if subprocess.run(command).returncode:
        die('cmake could not configure the project')
    stage('compile and link')
    command = ['cmake', '--build', str(build_dir), '--target', 'xc2_boot', '--parallel', str(args.jobs)]
    if os.environ.get('XC2_BUILD_ARGS'):   # for ninja itself, e.g. "-k 0" to see every error
        command += ['--'] + shlex.split(os.environ['XC2_BUILD_ARGS'])
    if subprocess.run(command).returncode:
        die('the build failed')


def host_cpu():
    try:
        flags = next(l for l in open('/proc/cpuinfo') if l.startswith('flags')).split()
    except (OSError, StopIteration):
        return 'compat'
    return 'fma' if 'fma' in flags and 'avx' in flags else 'compat'


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--exefs', required=True, type=Path, help='folder with the extracted modules (main, rtld, sdk, subsdk0..3)')
    ap.add_argument('--out', type=Path, default=default_out(), help='work and output folder (default: %(default)s)')
    ap.add_argument('--jobs', type=int, default=0, help='parallel jobs (default: from the free memory and the cores)')
    ap.add_argument('--cpu', choices=('auto', 'fma', 'compat'), default='auto')
    ap.add_argument('--sites', type=Path, default=Path(os.environ.get('XC2_SITES') or REPO / 'xc2' / 'sites'),
                    help='hook site lists (default: xc2/sites, or $XC2_SITES)')
    ap.add_argument('--skip-build', action='store_true', help='lift only')
    ap.add_argument('cmake', nargs='*', help='extra arguments for cmake, after --')
    args = ap.parse_args()
    args.exefs = args.exefs.expanduser().resolve()
    args.out = args.out.expanduser().resolve()
    if args.cpu == 'auto':
        args.cpu = host_cpu()
    if args.jobs < 1:
        # one compiler on a big lifted shard can take well over a gigabyte
        try:
            available = os.sysconf('SC_AVPHYS_PAGES') * os.sysconf('SC_PAGE_SIZE')
        except (ValueError, OSError):
            available = 8 << 30
        args.jobs = max(1, min(os.cpu_count() or 2, int(available // (1536 << 20))))
    check_requirements(args)
    lift_dir, build_dir = args.out / 'lift', args.out / 'build'
    lift_dir.mkdir(parents=True, exist_ok=True)
    lift(args, lift_dir)
    if args.skip_build:
        return
    build(args, lift_dir, build_dir)
    stage(f'done: {build_dir / "xc2_boot"}')


if __name__ == '__main__':
    main()
