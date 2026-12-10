#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Assemble the Linux release package: the tree at HEAD, the built launcher and shader translator, and every source the
game build would otherwise download.

    cargo build --release --manifest-path launcher/native/Cargo.toml
    python3 tools/linux/package_release.py --translator            # needs the .NET 10 SDK: builds tools/spirv_harness
    python3 tools/linux/package_release.py --version 0.1.0 --out dist

The package holds no game data and nothing built from it: the game is compiled on the player's computer.
"""
import argparse
import gzip
import hashlib
import io
import json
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
import setup           # noqa: E402

LAUNCHER = REPO / 'launcher' / 'native'
RYUBING = setup.SHADERS / 'third_party' / 'ryubing'
ASTCENC = Path('third_party/fefw-recomp/tools/textures/third_party/astc-encoder')

README = """XC2 NS2 per Linux (sperimentale) / XC2 NS2 for Linux (experimental)
Versione / version {version}

ITALIANO
 1. Estrai questa cartella dove vuoi e apri ./xc2-launcher
 2. Scheda "Installazione": premi "Installa pacchetti di sistema" (Arch, chiede la password).
 3. Scegli il tuo .nup 3.0.1, o la cartella del tuo dump, e premi "Installa / aggiorna".
 4. Alla fine premi "Gioca".
Il gioco NON e' incluso: viene compilato sul tuo PC dalla tua copia (puo' volerci parecchio).
Servono: x86-64, GPU Vulkan 1.3 con il suo driver, 16 GB di RAM, circa 60 GB liberi.
Non ancora provato con il gioco vero: se qualcosa va storto, guarda la scheda Log.

ENGLISH
 1. Extract this folder anywhere and open ./xc2-launcher
 2. "Install" tab: press "Install system packages" (Arch, asks for your password).
 3. Choose your own 3.0.1 .nup, or your dump folder, and press "Install / update".
 4. Then press "Play".
The game is NOT included: it is compiled on your computer from your own copy (this takes a long while).
Needs: x86-64, a Vulkan 1.3 GPU and its driver, 16 GB of RAM, about 60 GB of free disk.
Not yet tried with the retail game: if something fails, look at the Log tab.

Details: tools/linux/README.md. Licences: LICENSE, THIRD_PARTY_NOTICES.md, licenses/.
"""


def run(command, **kwargs):
    print('+ ' + ' '.join(str(c) for c in command), flush=True)
    return subprocess.run([str(c) for c in command], check=True, **kwargs)


class Log:
    log = staticmethod(lambda line: print(line, flush=True))


def translator():
    """Publish the shader translator self-contained into tools/spirv_harness, marked as prebuilt."""
    if not setup.stage_ryujinx(Log(), argparse.Namespace(ryubing=None)):
        sys.exit('error: the Ryujinx sources could not be fetched')
    shutil.rmtree(setup.HARNESS_DIR, ignore_errors=True)
    run(['dotnet', 'publish', setup.SHADERS / 'harness' / 'SpirvHarness.csproj', '-c', 'Release', '-r', 'linux-x64',
         '--self-contained', 'true', '-p:PublishSingleFile=true', '-p:DebugType=none', '-o', setup.HARNESS_DIR], cwd=REPO)
    if not (setup.HARNESS_DIR / 'spirv_harness').is_file():
        sys.exit('error: dotnet publish left no spirv_harness')
    (setup.HARNESS_DIR / 'PREBUILT').write_text('self-contained linux-x64 build of the release package\n', encoding='utf-8')


def sources(stage):
    """The source trees CMake's FetchContent would download, checked against the pins of deps.lock.json."""
    lock = json.loads((REPO / 'tools' / 'setup' / 'deps.lock.json').read_text(encoding='utf-8'))
    specs = {d['name']: d for d in lock['sources']}
    for name in build_game.BUNDLED_DEPS:
        spec = specs[name]
        print(f'==> {name}: {spec["url"]}', flush=True)
        with urllib.request.urlopen(spec['url'], timeout=300) as resp:
            data = resp.read()
        if hashlib.sha256(data).hexdigest() != spec['sha256']:
            sys.exit(f'error: {name} does not match the pinned sha256')
        with tempfile.TemporaryDirectory(dir=stage.parent) as tmp:
            if spec['url'].endswith('.zip'):
                with zipfile.ZipFile(io.BytesIO(data)) as z:
                    z.extractall(tmp)
            else:
                with tarfile.open(fileobj=io.BytesIO(data)) as t:
                    t.extractall(tmp, filter='data')
            top = list(Path(tmp).iterdir())
            if len(top) != 1 or not top[0].is_dir():
                sys.exit(f'error: {name} is not an archive with one folder')
            shutil.copytree(top[0], stage / 'third_party' / 'deps' / name, symlinks=True)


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


def package(version, out):
    launcher = LAUNCHER / 'target' / 'release' / 'xc2-launcher'
    if not launcher.is_file():
        sys.exit('error: build the launcher first (cargo build --release)')
    if not setup.prebuilt_harness():
        sys.exit('error: build the shader translator first (--translator)')
    if not fetch_nxrecomp.fetch(log=Log()):
        sys.exit('error: nxrecomp could not be fetched')
    build_game.fetch_astcenc()

    name = f'xc2-ns2-linux-{version}'
    out.mkdir(parents=True, exist_ok=True)
    stage = out / name
    shutil.rmtree(stage, ignore_errors=True)
    stage.mkdir()
    tree = run(['git', 'archive', '--format=tar', 'HEAD'], cwd=REPO, capture_output=True).stdout
    with tarfile.open(fileobj=io.BytesIO(tree)) as t:
        t.extractall(stage, filter='tar')

    clean = shutil.ignore_patterns('__pycache__', '.git', 'obj', 'bin')
    shutil.copy2(launcher, stage / 'xc2-launcher')
    shutil.copytree(REPO / 'third_party' / 'nxrecomp', stage / 'third_party' / 'nxrecomp',
                    ignore=shutil.ignore_patterns('__pycache__', '.git'))
    shutil.copytree(REPO / ASTCENC, stage / ASTCENC, ignore=shutil.ignore_patterns('.git'), symlinks=True)
    shutil.copytree(setup.HARNESS_DIR, stage / 'tools' / 'spirv_harness')
    # the translator's own sources, so that the package carries everything the binary was built from
    shutil.copytree(RYUBING, stage / RYUBING.relative_to(REPO), ignore=clean)
    sources(stage)
    licences(stage)
    (stage / 'LEGGIMI.txt').write_text(README.format(version=version), encoding='utf-8')

    archive = out / f'{name}-x86_64.tar.gz'
    with gzip.open(archive, 'wb', compresslevel=9) as gz, tarfile.open(fileobj=gz, mode='w') as t:
        t.add(stage, arcname=name, filter=owner_root)
    digest = hashlib.sha256(archive.read_bytes()).hexdigest()
    (out / (archive.name + '.sha256')).write_text(f'{digest}  {archive.name}\n', encoding='utf-8')
    shutil.rmtree(stage)
    print(f'==> {archive} ({archive.stat().st_size / 1e6:.1f} MB, sha256 {digest})', flush=True)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--translator', action='store_true', help='only build tools/spirv_harness')
    ap.add_argument('--version', default='dev')
    ap.add_argument('--out', type=Path, default=REPO / 'work' / 'dist')
    args = ap.parse_args()
    if args.translator:
        translator()
    else:
        package(args.version, args.out.resolve())


if __name__ == '__main__':
    main()
