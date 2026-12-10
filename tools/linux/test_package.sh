#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# The release test. Run it on Arch Linux with the packages of arch-packages.txt, xorg-server-xvfb and no network:
#     sh tools/linux/test_package.sh xc2-ns2-linux-<version>-x86_64.tar.gz
# It uses made-up modules instead of a game dump, so it ends where real shaders would be needed.
set -eu

package=$(realpath "$1")
work=$(mktemp -d)
mkdir -p "$work/home" "$work/nosites" "$work/dump/romfs"
export HOME="$work/home"
export XC2_SITES="$work/nosites"
export XC2_BUILD_ARGS="-k 0"
tar -xzf "$package" -C "$work"
root=$(echo "$work"/xc2-ns2-linux-*)

echo "== requirements"
python3 "$root/tools/linux/setup.py" --check

echo "== the launcher opens and stays open"
rc=0
xvfb-run -a timeout 10 "$root/xc2-launcher" >"$work/launcher.log" 2>&1 || rc=$?
cat "$work/launcher.log"
[ "$rc" = 124 ] || { echo "the launcher ended by itself with $rc"; exit 1; }

echo "== the shipped shader translator, on the stand-in shaders of the tree"
shaders="$root/third_party/fefw-recomp/tools/shaders"
python3 "$shaders/scripts/dksh_to_corpus.py" "$shaders/corpus/sascha_dksh" --out "$work/corpus" >/dev/null
"$root/tools/spirv_harness/spirv_harness" --batch "$work/corpus" --out "$work/spv" --no-val >"$work/translator.log" 2>&1 \
    || { tail -n 20 "$work/translator.log"; exit 1; }
tail -n 8 "$work/translator.log"
count=$(find "$work/spv" -name '*.spv' | wc -l)
echo "$count SPIR-V modules"
[ "$count" -gt 0 ]

echo "== setup from made-up modules, with nothing to download"
python3 "$root/tools/linux/make_fake_exefs.py" "$work/dump/exefs" >/dev/null
printf 'not an archive' >"$work/dump/romfs/bf2.ard"
rc=0
python3 "$root/tools/linux/setup.py" --install "$work/install" --dump "$work/dump" >"$work/setup.log" 2>&1 || rc=$?
tail -n 25 "$work/setup.log"
if ! python3 - "$work/install/setup/status.json" <<'EOF'
import json, sys
steps = {s['name']: s['state'] for s in json.load(open(sys.argv[1]))['steps']}
print(steps)
wrong = [name for name in ('ingest', 'build', 'translator', 'settings') if steps.get(name) != 'done']
if wrong:
    sys.exit('these steps did not finish: ' + ', '.join(wrong))
EOF
then
    echo "== the errors of setup.log, each once"
    grep -E 'error:|undefined reference|undefined symbol|^ *ld(\.lld)?: |CMake Error' "$work/install/setup/setup.log" \
        | sed "s#$root/##g" | awk '!seen[$0]++' | cut -c1-260 | head -50
    exit 1
fi
test -x "$work/install/xc2_boot"
echo "== passed (the shader step cannot pass without game data: setup ended with $rc)"
