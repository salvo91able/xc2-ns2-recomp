#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Set the game up on Linux from your own copy: unpack, build natively, translate the shaders, write the settings.

    python3 tools/linux/setup.py --nup "Xenoblade ... .nup"
    python3 tools/linux/setup.py --dump /path/to/dump [--romfs /path/to/romfs]

Everything lands in --install (default ~/.local/share/xc2recomp): the executable, nxrt.ini, launch.env, the shader
cache and the saves. The shader and pipeline steps are the ones of tools/setup/xc2_setup.py.
"""
import argparse
import hashlib
import importlib.util
import json
import os
import shutil
import subprocess
import sys
import tarfile
import tempfile
import urllib.request
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
sys.path.insert(0, str(REPO / 'tools' / 'setup'))
sys.path.insert(0, str(HERE))
import build_game  # noqa: E402
import fetch_nxrecomp  # noqa: E402
import xc2_setup   # noqa: E402

# the engine's names are those of a Windows build
xc2_setup.EXE_NAME = 'xc2_boot'
xc2_setup.HARNESS_NAME = 'spirv_harness'

SHADERS = REPO / 'third_party' / 'fefw-recomp' / 'tools' / 'shaders'
FONTS = REPO / 'third_party' / 'fefw-recomp' / 'runtime' / 'assets' / 'fonts'
MODULES = [name for name, _ in build_game.MODULES]
HARNESS_DIR = REPO / 'tools' / 'spirv_harness'
PACKAGES = HERE / 'arch-packages.txt'


def prebuilt_harness():
    """True in a release package: it carries the shader translator already built, and marked so."""
    return (HARNESS_DIR / 'PREBUILT').is_file() and (HARNESS_DIR / xc2_setup.HARNESS_NAME).is_file()


def arch_packages():
    lines = (line.strip() for line in PACKAGES.read_text(encoding='utf-8').splitlines())
    return [line for line in lines if line and not line.startswith('#')]


def default_install():
    return build_game.default_out()


def check_requirements():
    prebuilt = prebuilt_harness()
    if build_game.sdk_dir():
        # a release package brings everything it needs with it, its own Python included
        modules = [m for m in ('capstone', 'lz4', 'zstandard', 'ziglang') if importlib.util.find_spec(m) is None]
        if modules or not prebuilt:
            build_game.die('this package is incomplete (' + ', '.join(modules or ['shader translator']) +
                           ' missing): extract it again and start ./xc2-launcher from its folder')
        return
    needed = ['clang', 'clang++', 'cmake', 'ninja', 'git', 'pkg-config']
    if not prebuilt:
        needed += ['dotnet', 'patch']
    missing = [t for t in needed if not shutil.which(t)]
    modules = [m for m in ('capstone', 'lz4', 'zstandard') if importlib.util.find_spec(m) is None]
    libs = []
    if shutil.which('pkg-config'):
        for name in ('libavcodec', 'libavutil', 'dav1d', 'vpx', 'vorbis'):
            if subprocess.run(['pkg-config', '--exists', name]).returncode:
                libs.append(name)
    sdks = ''
    if not prebuilt and shutil.which('dotnet'):
        sdks = subprocess.run(['dotnet', '--list-sdks'], capture_output=True, text=True).stdout
    lines = []
    if missing:
        lines.append('missing programs: ' + ', '.join(missing))
    if modules:
        lines.append('missing Python modules: ' + ', '.join(modules))
    if libs:
        lines.append('missing libraries (pkg-config): ' + ', '.join(libs))
    if not prebuilt and shutil.which('dotnet') and not any(line.startswith(('10.', '11.')) for line in sdks.splitlines()):
        lines.append('the shader translator needs the .NET 10 SDK')
    if lines:
        packages = arch_packages() + ([] if prebuilt else ['dotnet-sdk'])
        lines.append('Arch: sudo pacman -S --needed ' + ' '.join(packages))
        build_game.die('\n  '.join(lines))


def forward_extraction(line):
    """The extractor's progress lines go on to the launcher."""
    if line.startswith('@extract '):
        print(line, flush=True)


def unpack_nup(r, nup, install):
    """The game and its add-ons out of the .nup. Which of its packages they are is the extractor's --plan."""
    extract = [sys.executable, REPO / 'tools' / 'analysis' / 'nup_extract.py', '--nup', nup]
    planned = subprocess.run(extract + ['--plan', '--build-id', build_game.MAIN_BUILD_ID], capture_output=True,
                             text=True)
    if planned.returncode:
        r.log('  ' + planned.stderr.strip()[-2000:])
        return False
    plan = json.loads(planned.stdout)
    r.log('  .nup: exefs of package %d, romfs of package %d, %d add-on(s)'
          % (plan['exefs'], plan['romfs'], len(plan['dlc'])))
    jobs = [['--pkg', str(plan[part]), '--part', part, '--out', install / part] for part in ('exefs', 'romfs')]
    if plan['dlc']:
        jobs.append(['--dlc', install / 'game' / 'dlc-301'])   # where the launcher points the runtime
    return all(r.run(extract + job + ['--progress'], on_line=forward_extraction) == 0 for job in jobs)


def ingest(r, args, install):
    started = r.step('ingest')
    exefs, romfs = install / 'exefs', install / 'romfs'
    if args.nup:
        # With the .nup there, always run: the extractor skips what is complete, so an interrupted setup resumes.
        if args.nup.is_file():
            if not unpack_nup(r, args.nup, install):
                return r.end_step('ingest', started, False, 'the .nup could not be unpacked')
            print('@extracted', flush=True)   # the launcher then asks whether to keep the .nup
        elif not ((exefs / 'main').is_file() and (romfs / 'bf2.ard').is_file()):
            return r.end_step('ingest', started, False, f'there is no {args.nup}')
    elif args.dump:
        dump = args.dump
        found = dump if (dump / 'main').is_file() else dump / 'exefs'
        if not all((found / m).is_file() for m in MODULES):
            return r.end_step('ingest', started, False, f'no NSO modules in {found}')
        rom = xc2_setup.find_romfs(dump, args.romfs)
        if rom is None:
            return r.end_step('ingest', started, False, 'no romfs with bf2.ard found: pass --romfs')
        if xc2_setup.junction(exefs, found, r) or xc2_setup.junction(romfs, rom, r):
            return r.end_step('ingest', started, False, 'could not link the dump into the install folder')
        xc2_setup.link_dlc(install, r, dump_hint=dump)
    elif not ((exefs / 'main').is_file() and (romfs / 'bf2.ard').is_file()):
        return r.end_step('ingest', started, False, 'give --nup or --dump (nothing is installed yet)')
    return r.end_step('ingest', started, True)


def build(r, args, install):
    started = r.step('build')
    if not fetch_nxrecomp.fetch(args.nxrecomp, log=r):
        return r.end_step('build', started, False, 'the lifter (nxrecomp) could not be fetched: download the archive named '
                          'in tools/setup/deps.lock.json and run tools/linux/fetch_nxrecomp.py --archive <file>')
    command = [sys.executable, HERE / 'build_game.py', '--exefs', install / 'exefs', '--out', install / 'work',
               '--jobs', str(args.jobs), '--cpu', args.cpu]
    if r.run(command, on_line=lambda line: (print(line, flush=True) if line.startswith('==>') else None,
                                             r.note_progress(line[:140]))):
        return r.end_step('build', started, False, f'the build failed, see {r.log_path}')
    exe = install / xc2_setup.EXE_NAME
    shutil.copy2(install / 'work' / 'build' / 'xc2_boot', exe.with_suffix('.new'))
    os.replace(exe.with_suffix('.new'), exe)
    for shared in (install / 'work' / 'build').glob('*.so*'):   # the libraries a package's build puts beside it
        shutil.copy2(shared, install / shared.name)
    return r.end_step('build', started, True)


def stage_ryujinx(r, args):
    """The three Ryujinx projects the shader translator is built from (setup_ryujinx.ps1 does this on Windows)."""
    dest = SHADERS / 'third_party' / 'ryubing'
    if (dest / 'src' / 'Ryujinx.Graphics.Shader').is_dir():
        return True
    spec = next(d for d in json.loads((REPO / 'tools' / 'setup' / 'deps.lock.json').read_text(encoding='utf-8'))['sources']
                if d['name'] == 'ryubing')
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        if args.ryubing:
            source = args.ryubing
        else:
            archive = tmp / 'ryubing.tar.gz'
            r.log(f'  downloading {spec["url"]}')
            try:
                with urllib.request.urlopen(spec['url'], timeout=300) as resp, open(archive, 'wb') as f:
                    shutil.copyfileobj(resp, f)
            except OSError as e:
                r.log(f'  download failed: {e}')
                return False
            if hashlib.sha256(archive.read_bytes()).hexdigest() != spec['sha256']:
                r.log('  the archive does not match the pinned sha256 in tools/setup/deps.lock.json')
                return False
            with tarfile.open(archive) as t:
                t.extractall(tmp / 'x', filter='data')
            source = next(p.parent.parent for p in (tmp / 'x').rglob('src/Ryujinx.Common'))
        if source.is_file():   # --ryubing may be the downloaded archive
            with tarfile.open(source) as t:
                t.extractall(tmp / 'x', filter='data')
            source = next(p.parent.parent for p in (tmp / 'x').rglob('src/Ryujinx.Common'))
        for project in ('Ryujinx.Common', 'Spv.Generator', 'Ryujinx.Graphics.Shader'):
            shutil.copytree(source / 'src' / project, dest / 'src' / project, dirs_exist_ok=True,
                            ignore=shutil.ignore_patterns('obj', 'bin'))
        for name in ('Directory.Build.props', 'Directory.Packages.props', 'global.json', 'nuget.config', 'LICENSE.txt'):
            shutil.copy2(source / name, dest / name)
    return True


def harness(r, args):
    started = r.step('translator')
    if prebuilt_harness():
        return r.end_step('translator', started, True, 'shipped with this package')
    if not stage_ryujinx(r, args):
        return r.end_step('translator', started, False,
                          'the Ryujinx sources could not be fetched: download the archive named in '
                          'tools/setup/deps.lock.json (ryubing) and pass it with --ryubing')
    if r.run(['dotnet', 'publish', SHADERS / 'harness' / 'SpirvHarness.csproj', '-c', 'Release', '-o', HARNESS_DIR], cwd=REPO,
             on_line=lambda line: r.note_progress(line.strip()[:140])):
        return r.end_step('translator', started, False, f'the shader translator did not build, see {r.log_path}')
    return r.end_step('translator', started, True)


def settings(r, install):
    started = r.step('settings')
    if not (install / 'nxrt.ini').is_file():
        (install / 'mods').mkdir(exist_ok=True)
        xc2_setup.write_ini(install, REPO)
    xc2_setup.launch_env(install)
    (install / 'save').mkdir(exist_ok=True)
    # The runtime looks for its fonts in fonts/ beside the executable: without them the game's shared fonts are empty.
    (install / 'fonts').mkdir(exist_ok=True)
    for font in FONTS.iterdir():
        shutil.copy2(font, install / 'fonts' / font.name)
    return r.end_step('settings', started, True)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--install', type=Path, default=default_install(), help='install folder (default: %(default)s)')
    source = ap.add_mutually_exclusive_group()
    source.add_argument('--nup', type=Path, help='the .nup of your own copy')
    source.add_argument('--dump', type=Path, help='a folder with your extracted dump (exefs/ and romfs/)')
    ap.add_argument('--romfs', type=Path, help='the romfs folder when it is not next to the exefs')
    ap.add_argument('--nxrecomp', type=Path, help='the pinned nxrecomp archive instead of downloading it')
    ap.add_argument('--ryubing', type=Path, help='Ryujinx/Ryubing sources (folder or archive) instead of downloading')
    ap.add_argument('--jobs', type=int, default=0)
    ap.add_argument('--cpu', choices=('auto', 'fma', 'compat'), default='auto')
    ap.add_argument('--check', action='store_true', help='only check that the needed tools are installed')
    args = ap.parse_args()
    check_requirements()
    if args.check:
        print('all tools are there')
        return 0
    for name in ('install', 'nup', 'dump', 'romfs', 'ryubing', 'nxrecomp'):
        value = getattr(args, name)
        if value is not None:
            setattr(args, name, value.expanduser().resolve())
    install = args.install
    install.mkdir(parents=True, exist_ok=True)
    r = xc2_setup.Runner(install, dry=False)
    r.total_steps = 5
    steps = (lambda: ingest(r, args, install), lambda: build(r, args, install), lambda: harness(r, args),
             lambda: settings(r, install),
             lambda: xc2_setup.step_shaders_package(r, REPO, install, sys.executable, args.jobs))
    for step in steps:
        if not step():
            r.write_status(state='failed')
            return 1
    r.write_status(state='done', note='ready to play')
    r.log('ready: ' + str(install / xc2_setup.EXE_NAME))
    return 0


if __name__ == '__main__':
    sys.exit(main())
