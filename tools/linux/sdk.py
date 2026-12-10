#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Build the SDK of a release package: everything of the game executable that does not come from the player's dump, as
static libraries, plus the recipe to compile and link the rest with the compiler the package carries (zig).

    python3 tools/linux/sdk.py [--work DIR] [--jobs N]          # leaves <work>/out (default: work/sdk/out)

This runs on the release builder (Debian/Ubuntu), never on the player's computer. It needs ziglang (the version in
ZIG_VERSION), cmake, ninja, pkg-config, git, nasm, objcopy, the ffnvcodec headers and the development files of X11,
Wayland, audio, libvpx, libvorbis and dav1d (.github/workflows/linux-release.yml has the exact list).

A release package carries that folder as sdk/, and tools/linux/build_game.py uses it when it is there (or the folder
XC2_SDK names).
"""
import argparse
import hashlib
import io
import json
import os
import re
import shlex
import shutil
import subprocess
import sys
import tarfile
import tempfile
import urllib.request
import zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
sys.path.insert(0, str(HERE))
import build_game      # noqa: E402
import fetch_nxrecomp  # noqa: E402

ZIG_VERSION = '0.17.1'
# the glibc the player's executable asks for at least: the builder's libraries must not need anything newer
TARGET = 'x86_64-linux-gnu.2.38'
# the libraries of the builder that the executable takes in statically; dav1d travels beside it as a shared object
STATIC_SYSTEM = ('vpx', 'vorbis', 'ogg')
FFMPEG_LIBS = ('avcodec', 'avutil')
LIBRARY = re.compile(r'^(?:-l(\w+)|(?:.*/)?lib(\w+)\.(?:a|so(?:\.\d+)*))$')


def run(command, **kwargs):
    print('+ ' + ' '.join(shlex.quote(str(c)) for c in command), flush=True)
    return subprocess.run([str(c) for c in command], check=True, **kwargs)


def lock_entry(name):
    lock = json.loads((REPO / 'tools' / 'setup' / 'deps.lock.json').read_text(encoding='utf-8'))
    return next(d for d in lock['sources'] if d['name'] == name)


def fetch_deps():
    """third_party/deps/<name>: the source trees CMake's FetchContent would download, checked against deps.lock.json."""
    root = REPO / 'third_party' / 'deps'
    root.mkdir(parents=True, exist_ok=True)
    for name in build_game.BUNDLED_DEPS:
        if (root / name).is_dir():
            continue
        spec = lock_entry(name)
        print(f'==> {name}: {spec["url"]}', flush=True)
        with urllib.request.urlopen(spec['url'], timeout=300) as resp:
            data = resp.read()
        if hashlib.sha256(data).hexdigest() != spec['sha256']:
            sys.exit(f'error: {name} does not match the pinned sha256')
        with tempfile.TemporaryDirectory(dir=root) as tmp:
            if spec['url'].endswith('.zip'):
                with zipfile.ZipFile(io.BytesIO(data)) as z:
                    z.extractall(tmp)
            else:
                with tarfile.open(fileobj=io.BytesIO(data)) as t:
                    t.extractall(tmp, filter='data')
            top = list(Path(tmp).iterdir())
            if len(top) != 1 or not top[0].is_dir():
                sys.exit(f'error: {name} is not an archive with one folder')
            shutil.move(top[0], root / name)


def ffmpeg(work, jobs, vulkan_include):
    """A small static FFmpeg with only what the movie player uses (src/media/video_ffmpeg.cpp): the AV1, VP9 and VP8
    decoders with NVDEC and Vulkan Video. Nothing of it needs a library at link time; the drivers are loaded at run time."""
    spec = lock_entry('ffmpeg')
    prefix = work / 'ffmpeg'
    stamp = prefix / '.stamp'
    if stamp.is_file() and stamp.read_text(encoding='utf-8') == spec['commit']:
        return prefix
    src, build = work / 'ffmpeg-src', work / 'ffmpeg-build'
    for folder in (src, build, prefix):
        shutil.rmtree(folder, ignore_errors=True)
    run(['git', '-c', 'advice.detachedHead=false', 'clone', '--quiet', '--depth', '1', '--branch', spec['ref'],
         spec['url'], src])
    head = run(['git', '-C', src, 'rev-parse', 'HEAD'], capture_output=True, text=True).stdout.strip()
    if head != spec['commit']:
        sys.exit(f'error: FFmpeg {spec["ref"]} is commit {head}, not the pinned {spec["commit"]}')
    build.mkdir(parents=True)
    run([src / 'configure', f'--prefix={prefix}', '--disable-shared', '--enable-static', '--disable-debug',
         '--disable-autodetect', '--disable-everything', '--disable-programs', '--disable-doc', '--disable-network',
         '--disable-avdevice', '--disable-avfilter', '--disable-avformat', '--disable-swscale', '--disable-swresample',
         '--enable-ffnvcodec', '--enable-nvdec', '--enable-vulkan', '--enable-decoder=av1,vp9,vp8',
         '--enable-parser=av1,vp9,vp8',
         '--enable-hwaccel=av1_nvdec,vp9_nvdec,vp8_nvdec,av1_vulkan,vp9_vulkan',
         f'--extra-cflags=-I{vulkan_include}'], cwd=build)
    run(['make', f'-j{jobs}'], cwd=build, stdout=subprocess.DEVNULL)
    run(['make', 'install'], cwd=build, stdout=subprocess.DEVNULL)
    shutil.copy2(src / 'COPYING.LGPLv2.1', prefix / 'COPYING.LGPLv2.1')
    stamp.write_text(spec['commit'], encoding='utf-8')
    return prefix


def wrappers(work):
    """cc, c++, ar and ranlib for CMake: zig, aimed at the release target."""
    folder = work / 'bin'
    folder.mkdir(parents=True, exist_ok=True)
    zig = f'{shlex.quote(sys.executable)} -m ziglang'
    common = ' '.join(shlex.quote(a) for a in (
        '-target', TARGET, '-g0', f'-ffile-prefix-map={REPO}=xc2', '-Wno-date-time',
        # X11, Wayland and the like come from the builder; behind zig's own headers, so that they win nothing else
        '-idirafter', '/usr/include', '-idirafter', '/usr/include/x86_64-linux-gnu'))
    commands = {'cc': f'cc {common}', 'cxx': f'c++ {common}', 'ar': 'ar', 'ranlib': 'ranlib'}
    paths = {}
    for name, command in commands.items():
        path = folder / f'zig-{name}'
        path.write_text(f'#!/bin/sh\nexec {zig} {command} "$@"\n', encoding='utf-8')
        path.chmod(0o755)
        paths[name] = path
    return paths


def fake_lift(work, jobs):
    """The lifter's output for made-up modules: it stands for the game while the rest is compiled and linked."""
    exefs, sites, out = work / 'fake-exefs', work / 'no-sites', work / 'fake'
    sites.mkdir(parents=True, exist_ok=True)
    run([sys.executable, HERE / 'make_fake_exefs.py', exefs])
    run([sys.executable, HERE / 'build_game.py', '--exefs', exefs, '--out', out, '--sites', sites, '--jobs', str(jobs),
         '--skip-build'])
    return out / 'lift'


def cmake_build(work, jobs, lift_dir, ffmpeg_prefix):
    build = work / 'build'
    tools = wrappers(work)
    env = dict(os.environ, PKG_CONFIG_PATH=str(ffmpeg_prefix / 'lib' / 'pkgconfig'))
    command = ['cmake', '-S', REPO / 'xc2' / 'linux', '-B', build, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release',
               f'-DCMAKE_C_COMPILER={tools["cc"]}', f'-DCMAKE_CXX_COMPILER={tools["cxx"]}',
               f'-DCMAKE_AR={tools["ar"]}', f'-DCMAKE_RANLIB={tools["ranlib"]}',
               f'-DXC2_LIFT_DIR={lift_dir}', '-DXC2_CPU=compat']
    command += build_game.bundled_sources() + shlex.split(os.environ.get('XC2_CMAKE_ARGS', ''))
    run(command, env=env)
    # the runtime's MSVC "#pragma comment(lib, ...)" lines end up in the objects, and zig's linker obeys them: they are
    # taken out below, before the one link that matters. This build's own link may therefore fail.
    subprocess.run(['cmake', '--build', str(build), '--target', 'xc2_boot', '--parallel', str(jobs), '--', '-k', '0'],
                   env=env)
    commands = run(['ninja', '-C', build, '-t', 'commands', 'xc2_boot'], capture_output=True, text=True).stdout
    return build, commands.splitlines()


def lift_flags(commands, lift_dir):
    """The compiler flags of a lifted file, without the paths and the output options."""
    marker = str(lift_dir / 'main') + os.sep
    line = next(c for c in commands if ' -c ' + marker in c)
    tokens = iter(shlex.split(line)[1:])
    flags = []
    for token in tokens:
        if token in ('-o', '-c', '-MT', '-MF'):
            next(tokens)
        elif token == '-MD' or token.startswith('-I'):
            continue
        elif token == '-isystem':
            path = Path(next(tokens))
            # the lifted code needs only the compatibility headers (it is given nxrt_crt.h with -include)
            if path.parts[-3:] == ('compat', 'linux', 'include'):
                flags += ['-isystem', '{repo}/' + path.resolve().relative_to(REPO).as_posix()]
        else:
            flags.append(token)
    if '-isystem' not in flags:
        sys.exit('error: the compile command has no compatibility headers')
    return flags


def system_library(name):
    path = Path(run(['gcc', f'-print-file-name=lib{name}.a'], capture_output=True, text=True).stdout.strip())
    if not path.is_file():
        sys.exit(f'error: no static lib{name}.a on this system')
    return path


def link_recipe(commands, build, ffmpeg_prefix, sdk):
    """The link command with placeholders, and every file it names copied into the SDK."""
    line = commands[-1].removeprefix(': && ').removesuffix(' && :')
    tokens = iter(shlex.split(line)[1:])
    lib, shared = sdk / 'lib', sdk / 'so'
    lib.mkdir(parents=True, exist_ok=True)
    shared.mkdir(parents=True, exist_ok=True)
    args = []

    def take(source, name=None, folder=lib):
        name = name or source.name
        target = folder / name
        if not target.is_file():
            shutil.copy2(source, target)
        return '{sdk}/' + f'{folder.name}/{name}'

    for token in tokens:
        match = LIBRARY.match(token)
        name = match and (match.group(1) or match.group(2))
        if token == '-o':
            next(tokens)
            args += ['-o', '{out}']
        elif token.startswith('-Wl,-rpath'):
            continue
        elif token.endswith('.o'):
            args.append(take(build / token))
        elif name in FFMPEG_LIBS:
            args.append(take(ffmpeg_prefix / 'lib' / f'lib{name}.a'))
        elif name in STATIC_SYSTEM:
            args.append(take(system_library(name)))
        elif name == 'dav1d':
            found = Path(token) if token.startswith('/') else Path(
                run(['gcc', '-print-file-name=libdav1d.so'], capture_output=True, text=True).stdout.strip())
            real = found.resolve()
            soname = re.search(r'\(SONAME\).*\[(.+)\]',
                               run(['readelf', '-d', real], capture_output=True, text=True).stdout).group(1)
            args.append(take(real, soname, shared))
        elif token.endswith('.a'):
            if Path(token).name.startswith('libxc2_lift_'):
                args.append('{lift}/' + Path(token).name)
            else:
                args.append(take(build / token))
        else:
            args.append(token)
    # the shared objects travel beside the executable
    args.append('-Wl,-rpath,$ORIGIN')
    return args


def strip_objects(sdk):
    """No debug information, and no library requests left over from the runtime's MSVC pragmas."""
    for path in sorted((sdk / 'lib').iterdir()):
        run(['objcopy', '--strip-debug', '--remove-section=.deplibs', path])


def licences(sdk, ffmpeg_prefix):
    """The licence files of everything the SDK carries, compiled or as headers."""
    out = sdk / 'licenses'
    sources = [(name, REPO / 'third_party' / 'deps' / name) for name in build_game.BUNDLED_DEPS]
    sources += [('astc-encoder', REPO / 'third_party' / 'fefw-recomp' / 'tools' / 'textures' / 'third_party' / 'astc-encoder'),
                ('nxrecomp', REPO / 'third_party' / 'nxrecomp')]
    for name, folder in sources:
        files = [f for f in folder.iterdir() if f.is_file() and
                 f.name.upper().startswith(('LICENSE', 'LICENCE', 'COPYING', 'NOTICE'))]
        if not files:
            sys.exit(f'error: no licence file in {folder}')
        (out / name).mkdir(parents=True, exist_ok=True)
        for file in files:
            shutil.copy2(file, out / name / file.name)
    (out / 'ffmpeg').mkdir(parents=True, exist_ok=True)
    shutil.copy2(ffmpeg_prefix / 'COPYING.LGPLv2.1', out / 'ffmpeg' / 'COPYING.LGPLv2.1')
    for package in ('libvpx-dev', 'libvorbis-dev', 'libogg-dev', 'libdav1d-dev'):
        (out / package).mkdir(parents=True, exist_ok=True)
        shutil.copy2(Path('/usr/share/doc') / package / 'copyright', out / package / 'copyright')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--work', type=Path, default=REPO / 'work' / 'sdk', help='scratch folder (default: %(default)s)')
    ap.add_argument('--jobs', type=int, default=os.cpu_count() or 2)
    args = ap.parse_args()
    work = args.work.resolve()
    sdk = work / 'out'
    work.mkdir(parents=True, exist_ok=True)
    version = run([sys.executable, '-m', 'ziglang', 'version'], capture_output=True, text=True).stdout.strip()
    if version != ZIG_VERSION:
        sys.exit(f'error: zig {version} is installed, the SDK is made with {ZIG_VERSION} (pip install ziglang=={ZIG_VERSION})')
    if not fetch_nxrecomp.fetch():
        sys.exit('error: nxrecomp could not be fetched')
    fetch_deps()
    build_game.fetch_astcenc()
    vulkan = Path(os.environ.get('XC2_VULKAN_INCLUDE') or REPO / 'third_party' / 'deps' / 'vulkan_headers' / 'include')
    prefix = ffmpeg(work, args.jobs, vulkan)
    lift_dir = fake_lift(work, args.jobs)
    build, commands = cmake_build(work, args.jobs, lift_dir, prefix)

    shutil.rmtree(sdk, ignore_errors=True)
    sdk.mkdir()
    recipe = {'zig': ZIG_VERSION, 'target': TARGET,
              'includes': ['third_party/nxrecomp/recomp/include'],
              'lift_flags': lift_flags(commands, lift_dir),
              'link': link_recipe(commands, build, prefix, sdk)}
    strip_objects(sdk)
    (sdk / 'recipe.json').write_text(json.dumps(recipe, indent=1) + '\n', encoding='utf-8')
    licences(sdk, prefix)

    # the recipe must work as it will on the player's computer: the same made-up modules, through build_game.py
    shutil.rmtree(work / 'check', ignore_errors=True)
    run([sys.executable, HERE / 'build_game.py', '--exefs', work / 'fake-exefs', '--out', work / 'check',
         '--sites', work / 'no-sites', '--jobs', str(args.jobs)], env=dict(os.environ, XC2_SDK=str(sdk)))
    # it starts: without a dump it prints how it is used and ends with 2
    done = subprocess.run([str(work / 'check' / 'build' / 'xc2_boot'), '--help'], capture_output=True, text=True)
    if 'usage: xc2_boot' not in done.stdout + done.stderr:
        sys.exit(f'error: the executable of the recipe does not start ({done.returncode}): {done.stdout}{done.stderr}')
    print(f'==> {sdk}', flush=True)


if __name__ == '__main__':
    main()
