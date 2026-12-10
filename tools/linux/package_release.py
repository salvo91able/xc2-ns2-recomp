#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Assemble the Linux release package. It holds programs and what compiling the game needs, nothing to install and no
source files: the launcher, the shader translator, a Python with the compiler (zig) in it, the precompiled runtime
(tools/linux/sdk.py) and the project's scripts as compiled Python.

    cargo build --release --manifest-path launcher/native/Cargo.toml
    python3 tools/linux/package_release.py --translator                      # .NET 10 SDK: builds tools/spirv_harness
    python3 tools/linux/sdk.py                                               # on Ubuntu 24.04: builds work/sdk/out
    python3 tools/linux/package_release.py --version 0.2.0 --sdk work/sdk/out --out dist      # needs uv

The package holds no game data and nothing built from it: the game is compiled on the player's computer. The sources
of what it does hold are this repository at the commit it names, and the archives pinned in tools/setup/deps.lock.json.
"""
import argparse
import gzip
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tarfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
sys.path.insert(0, str(HERE))
import build_game      # noqa: E402
import fetch_nxrecomp  # noqa: E402
import sdk             # noqa: E402
import setup           # noqa: E402

LAUNCHER = REPO / 'launcher' / 'native'
UV_PYTHON = '3.13.14'   # uv checks the download against the sha256 it ships for this version
PYTHON_PACKAGES = ('capstone==5.0.9', 'lz4==4.4.5', 'zstandard==0.25.0', f'ziglang=={sdk.ZIG_VERSION}')

# the scripts the setup and the launcher run: compiled, each behind a stub that keeps its name
SCRIPTS = (
    'tools/linux/setup.py', 'tools/linux/build_game.py', 'tools/linux/fetch_nxrecomp.py',
    'tools/setup/xc2_setup.py', 'tools/analysis/nup_extract.py', 'tools/shader/patch_ds_samplers.py',
    'tools/shader/spv_rename.py', 'tools/shader/cache/build_cache.py', 'tools/shader/cache/ard_index.py',
    'tools/shader/cache/extract_embedded.py', 'tools/shader/cache/pack.py',
)
# what is copied as it is: data, and the headers the lifted code is compiled with
DATA = (
    'LICENSE', 'THIRD_PARTY_NOTICES.md', 'licenses', 'tools/setup/deps.lock.json', 'config/nxrt.ini.in',
    'config/keys.tsv', 'xc2/sites', 'xc2/LICENSE', 'third_party/fefw-recomp/LICENSE',
    'third_party/fefw-recomp/runtime/assets/fonts', 'third_party/fefw-recomp/runtime/compat/linux/include',
    'third_party/nxrecomp/LICENSE', 'third_party/nxrecomp/recomp/LICENSE', 'third_party/nxrecomp/recomp/THIRD_PARTY.md',
    'third_party/nxrecomp/recomp/include',
)
# folders of Python code that are compiled file by file
PACKAGE_CODE = ('third_party/nxrecomp/recomp/nxrecomp', 'third_party/nxrecomp/recomp/games/xc2ns2')

STUB = """# Compiled module (source {digest}); SOURCE.txt in the package folder says where the source is.
from importlib.machinery import SourcelessFileLoader as _Loader
exec(_Loader(__name__, __file__ + 'c').get_code(__name__))
"""
COMPILE = """
import json, py_compile, sys
for source, target, shown in json.load(sys.stdin):
    py_compile.compile(source, cfile=target, dfile=shown, doraise=True,
                       invalidation_mode=py_compile.PycInvalidationMode.UNCHECKED_HASH)
"""

README = """XC2 NS2 per Linux (sperimentale) / XC2 NS2 for Linux (experimental)
Versione / version {version}

ITALIANO
 1. Estrai questa cartella dove vuoi e apri ./xc2-launcher
 2. Scheda "Installazione": scegli il tuo .nup 3.0.1, o la cartella del tuo dump, e premi "Installa / aggiorna".
 3. Alla fine premi "Gioca".
Non devi installare nulla: compilatore, librerie e Python sono dentro il pacchetto. Serve solo il driver Vulkan
della tua scheda video.
Il gioco NON e' incluso: viene compilato sul tuo PC dalla tua copia (puo' volerci parecchio).
Servono: x86-64, GPU Vulkan 1.3, glibc 2.38 o piu' recente, 16 GB di RAM, circa 60 GB liberi.
Non ancora provato con il gioco vero: se qualcosa va storto, guarda la scheda Log.

ENGLISH
 1. Extract this folder anywhere and open ./xc2-launcher
 2. "Install" tab: choose your own 3.0.1 .nup, or your dump folder, and press "Install / update".
 3. Then press "Play".
Nothing to install: compiler, libraries and Python are in the package. Only your graphics card's Vulkan driver is
needed.
The game is NOT included: it is compiled on your computer from your own copy (this takes a long while).
Needs: x86-64, a Vulkan 1.3 GPU, glibc 2.38 or newer, 16 GB of RAM, about 60 GB of free disk.
Not yet tried with the retail game: if something fails, look at the Log tab.

Licences: LICENSE, THIRD_PARTY_NOTICES.md, licenses/. Source code: SOURCE.txt.
"""

SOURCE = """This package is built from https://github.com/{repository}
at commit {commit}.

Its third-party parts and the exact archives or commits they come from are listed in tools/setup/deps.lock.json.
libvpx, libvorbis, libogg and libdav1d are those of Ubuntu 24.04 (https://packages.ubuntu.com/source/noble/).
The Python in python/ is a python-build-standalone build (https://github.com/astral-sh/python-build-standalone),
with {packages} from PyPI.
"""


def run(command, **kwargs):
    print('+ ' + ' '.join(str(c) for c in command), flush=True)
    return subprocess.run([str(c) for c in command], check=True, **kwargs)


def translator():
    """Publish the shader translator self-contained into tools/spirv_harness, marked as prebuilt."""
    if not setup.stage_ryujinx(fetch_nxrecomp.Log(), argparse.Namespace(ryubing=None)):
        sys.exit('error: the Ryujinx sources could not be fetched')
    shutil.rmtree(setup.HARNESS_DIR, ignore_errors=True)
    run(['dotnet', 'publish', setup.SHADERS / 'harness' / 'SpirvHarness.csproj', '-c', 'Release', '-r', 'linux-x64',
         '--self-contained', 'true', '-p:PublishSingleFile=true', '-p:DebugType=none',
         '-p:InvariantGlobalization=true', '-o', setup.HARNESS_DIR], cwd=REPO)
    if not (setup.HARNESS_DIR / 'spirv_harness').is_file():
        sys.exit('error: dotnet publish left no spirv_harness')
    (setup.HARNESS_DIR / 'PREBUILT').write_text('self-contained linux-x64 build of the release package\n', encoding='utf-8')


def bundled_python(stage, work):
    """stage/python: a relocatable CPython with the packages the scripts need, zig among them."""
    downloads = work / 'python'
    shutil.rmtree(downloads, ignore_errors=True)
    run(['uv', 'python', 'install', UV_PYTHON, '--install-dir', downloads, '--no-bin'])
    found = [d for d in downloads.iterdir() if d.is_dir() and not d.is_symlink() and UV_PYTHON in d.name]
    if len(found) != 1:
        sys.exit(f'error: expected one Python {UV_PYTHON} in {downloads}, found {found}')
    python = stage / 'python'
    shutil.copytree(found[0], python, symlinks=True)
    run(['uv', 'pip', 'install', '--python', python / 'bin' / 'python3', '--break-system-packages',
         '--link-mode', 'copy', *PYTHON_PACKAGES])
    trim_python(python)
    return python / 'bin' / 'python3'


def remove(path):
    if path.is_symlink() or path.is_file():
        path.unlink()
    elif path.is_dir():
        shutil.rmtree(path)


def trim_python(python):
    """Drop what no script uses: test suites, Tk, headers, and zig's libraries for other systems."""
    lib = next((python / 'lib').glob('python3.*'))
    for name in ('test', 'idlelib', 'tkinter', 'turtledemo', 'ensurepip'):
        remove(lib / name)
    for path in (python / 'lib').iterdir():
        if path.name.startswith(('tcl', 'tk', 'itcl', 'thread', 'libtcl', 'libtk')):
            remove(path)
    remove(python / 'include')
    remove(python / 'share')
    zig = lib / 'site-packages' / 'ziglang'
    libc = zig / 'lib' / 'libc'
    for path in libc.iterdir():
        if path.name not in ('glibc', 'include'):
            remove(path)
    keep = {'generic-glibc', 'x86_64-linux-gnu', 'x86-linux-gnu', 'x86-linux-any', 'any-linux-any'}
    for path in (libc / 'include').iterdir():
        if path.name not in keep:
            remove(path)
    for name in ('lib/libtsan', 'lib/docs', 'doc'):
        remove(zig / name)
    for path in [*(lib / 'site-packages').glob('pip*'), *(python / 'bin').glob('pip*')]:
        remove(path)
    for cache in python.rglob('__pycache__'):
        shutil.rmtree(cache, ignore_errors=True)


def compiled(stage, python):
    """The project's Python code as .pyc, each behind a stub of the same name so that every path keeps working."""
    names = list(SCRIPTS)
    for folder in PACKAGE_CODE:
        names += [p.relative_to(REPO).as_posix() for p in sorted((REPO / folder).rglob('*.py'))
                  if '__pycache__' not in p.parts]
    jobs = []
    for name in names:
        target = stage / name
        target.parent.mkdir(parents=True, exist_ok=True)
        jobs.append((str(REPO / name), str(target) + 'c', 'xc2:' + name))
        digest = hashlib.sha256((REPO / name).read_bytes()).hexdigest()[:16]
        target.write_text(STUB.format(digest=digest), encoding='utf-8')
    run([python, '-I', '-c', COMPILE], input=json.dumps(jobs), text=True)


def licences(stage):
    """The licence files of what is linked into the two prebuilt programs."""
    out = stage / 'licenses' / 'launcher-crates'
    out.mkdir(parents=True, exist_ok=True)
    metadata = json.loads(run(['cargo', 'metadata', '--format-version', '1', '--locked', '--filter-platform',
                               'x86_64-unknown-linux-gnu', '--manifest-path', LAUNCHER / 'Cargo.toml'],
                              capture_output=True, text=True).stdout)
    index = []
    for package in sorted(metadata['packages'], key=lambda p: (p['name'], p['version'])):
        if not package.get('source'):
            continue
        name = f'{package["name"]}-{package["version"]}'
        index.append(f'{name}\t{package.get("license") or "see its files"}\t{package.get("repository") or ""}')
        for file in Path(package['manifest_path']).parent.iterdir():
            if file.is_file() and file.name.upper().startswith(('LICENSE', 'LICENCE', 'COPYING', 'NOTICE', 'COPYRIGHT', 'UNLICENSE')):
                (out / name).mkdir(exist_ok=True)
                shutil.copy2(file, out / name / file.name)
    (out / 'INDEX.tsv').write_text('\n'.join(index) + '\n', encoding='utf-8')
    dotnet = Path(shutil.which('dotnet')).resolve().parent
    for file in ('LICENSE.txt', 'ThirdPartyNotices.txt'):
        if (dotnet / file).is_file():
            (stage / 'licenses' / 'dotnet').mkdir(exist_ok=True)
            shutil.copy2(dotnet / file, stage / 'licenses' / 'dotnet' / file)


def owner_root(info):
    info.uid = info.gid = 0
    info.uname = info.gname = 'root'
    return info


def package(version, sdk_folder, out):
    launcher = LAUNCHER / 'target' / 'release' / 'xc2-launcher'
    if not launcher.is_file():
        sys.exit('error: build the launcher first (cargo build --release)')
    if not setup.prebuilt_harness():
        sys.exit('error: build the shader translator first (--translator)')
    if not (sdk_folder / 'recipe.json').is_file():
        sys.exit(f'error: no SDK in {sdk_folder} (tools/linux/sdk.py)')
    if not fetch_nxrecomp.fetch():
        sys.exit('error: nxrecomp could not be fetched')

    name = f'xc2-ns2-linux-{version}'
    out.mkdir(parents=True, exist_ok=True)
    stage = out / name
    shutil.rmtree(stage, ignore_errors=True)
    stage.mkdir()
    clean = shutil.ignore_patterns('__pycache__', '.git', '*.py')
    for item in DATA:
        source, target = REPO / item, stage / item
        target.parent.mkdir(parents=True, exist_ok=True)
        if source.is_dir():
            shutil.copytree(source, target, ignore=clean, dirs_exist_ok=True)
        else:
            shutil.copy2(source, target)
    shutil.copy2(launcher, stage / 'xc2-launcher')
    (stage / 'xc2-launcher').chmod(0o755)
    shutil.copytree(setup.HARNESS_DIR, stage / 'tools' / 'spirv_harness')
    shutil.copytree(sdk_folder, stage / 'sdk', ignore=shutil.ignore_patterns('licenses'))
    shutil.copytree(sdk_folder / 'licenses', stage / 'licenses', dirs_exist_ok=True)
    python = bundled_python(stage, out)
    compiled(stage, python)
    licences(stage)
    shutil.copy2(setup.SHADERS / 'third_party' / 'ryubing' / 'LICENSE.txt', stage / 'licenses' / 'Ryubing-LICENSE.txt')
    (stage / 'LEGGIMI.txt').write_text(README.format(version=version), encoding='utf-8')
    commit = run(['git', '-C', REPO, 'rev-parse', 'HEAD'], capture_output=True, text=True).stdout.strip()
    (stage / 'SOURCE.txt').write_text(SOURCE.format(
        repository=os.environ.get('GITHUB_REPOSITORY') or 'salvo91able/xc2-ns2-recomp', commit=commit,
        packages=', '.join(PYTHON_PACKAGES)), encoding='utf-8')

    archive = out / f'{name}-x86_64.tar.gz'
    with gzip.open(archive, 'wb', compresslevel=9) as gz, tarfile.open(fileobj=gz, mode='w') as t:
        t.add(stage, arcname=name, filter=owner_root)
    digest = hashlib.sha256(archive.read_bytes()).hexdigest()
    (out / (archive.name + '.sha256')).write_text(f'{digest}  {archive.name}\n', encoding='utf-8')
    shutil.rmtree(stage)
    shutil.rmtree(out / 'python', ignore_errors=True)
    print(f'==> {archive} ({archive.stat().st_size / 1e6:.1f} MB, sha256 {digest})', flush=True)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--translator', action='store_true', help='only build tools/spirv_harness')
    ap.add_argument('--version', default='dev')
    ap.add_argument('--sdk', type=Path, default=REPO / 'work' / 'sdk' / 'out', help='the output of tools/linux/sdk.py')
    ap.add_argument('--out', type=Path, default=REPO / 'work' / 'dist')
    args = ap.parse_args()
    if args.translator:
        translator()
    else:
        package(args.version, args.sdk.resolve(), args.out.resolve())


if __name__ == '__main__':
    main()
