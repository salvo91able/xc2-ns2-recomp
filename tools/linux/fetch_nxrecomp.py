#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Fetch the pinned nxrecomp lifter (tools/setup/deps.lock.json) into third_party/nxrecomp.

    python3 tools/linux/fetch_nxrecomp.py [--archive nxrecomp-....tar.gz]
"""
import argparse
import json
import shutil
import sys
import urllib.request  # noqa: F401  (xc2_setup.fetch_nxrecomp downloads through it)
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO / 'tools' / 'setup'))
import xc2_setup  # noqa: E402


class Log:
    dry = False
    log = staticmethod(lambda line: print(line, flush=True))


def present():
    return (REPO / 'third_party' / 'nxrecomp' / 'recomp' / 'nxrecomp' / '__main__.py').is_file()


def fetch(archive=None, log=Log()):
    """Return True when the lifter is in place. The archive is checked against the pinned sha256."""
    if present():
        return True
    lock = json.loads((REPO / 'tools' / 'setup' / 'deps.lock.json').read_text(encoding='utf-8'))
    spec = next(d for d in lock['sources'] if d['name'] == 'nxrecomp')
    if archive is not None:
        if xc2_setup.sha256_of(Path(archive)) != spec['sha256']:
            log.log('the archive does not match the pinned sha256 in tools/setup/deps.lock.json')
            return False
        cache = REPO / 'work' / 'setup' / spec['url'].rsplit('/', 1)[-1]
        cache.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(archive, cache)
    try:
        return xc2_setup.fetch_nxrecomp(log, REPO, spec, REPO / spec.get('dest', 'third_party/nxrecomp')) == 0
    except OSError as e:
        log.log(f'download failed: {e}')
        return False


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--archive', type=Path, help='an already downloaded copy of the pinned archive')
    args = ap.parse_args()
    return 0 if fetch(args.archive) else 1


if __name__ == '__main__':
    sys.exit(main())
