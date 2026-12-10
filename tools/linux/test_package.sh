#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# The release test. Run it from a checkout, on Arch Linux with no compiler, no Python and no network (only what a
# desktop has: X11, OpenGL, the Vulkan loader, plus xorg-server-xvfb for the screen):
#     sh tools/linux/test_package.sh xc2-ns2-linux-<version>-x86_64.tar.gz
# It uses made-up modules instead of a game dump, so it ends where real shaders would be needed.
set -eu

repo=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
package=$(realpath "$1")
work=$(mktemp -d)
mkdir -p "$work/home" "$work/nosites" "$work/dump/romfs"
export HOME="$work/home"
export PYTHONDONTWRITEBYTECODE=1
tar -xzf "$package" -C "$work"
root=$(echo "$work"/xc2-ns2-linux-*)
py="$root/python/bin/python3"

echo "== nothing to build with on this system"
for tool in gcc g++ clang cmake ninja python3; do
    if command -v "$tool" >/dev/null 2>&1; then echo "note: this system has $tool"; fi
done

echo "== no source files outside the Python and compiler runtime"
sources=$(find "$root" -path "$root/python" -prune -o -type f \
    \( -name '*.c' -o -name '*.cc' -o -name '*.cpp' -o -name '*.cs' -o -name '*.rs' \) -print)
[ -z "$sources" ] || { echo "$sources" | head -n 20; exit 1; }
for script in $(find "$root" -path "$root/python" -prune -o -type f -name '*.py' -print); do
    grep -q '^exec(_Loader(__name__' "$script" || { echo "not a compiled stub: $script"; exit 1; }
done

echo "== requirements"
"$py" "$root/tools/linux/setup.py" --check

echo "== the launcher opens and stays open"
rc=0
xvfb-run -a timeout 10 "$root/xc2-launcher" >"$work/launcher.log" 2>&1 || rc=$?
cat "$work/launcher.log"
[ "$rc" = 124 ] || { echo "the launcher ended by itself with $rc"; exit 1; }

echo "== the shipped shader translator, on the stand-in shaders of the tree"
shaders="$repo/third_party/fefw-recomp/tools/shaders"
"$py" "$shaders/scripts/dksh_to_corpus.py" "$shaders/corpus/sascha_dksh" --out "$work/corpus" >/dev/null
"$root/tools/spirv_harness/spirv_harness" --batch "$work/corpus" --out "$work/spv" --no-val >"$work/translator.log" 2>&1 \
    || { tail -n 20 "$work/translator.log"; exit 1; }
tail -n 8 "$work/translator.log"
count=$(find "$work/spv" -name '*.spv' | wc -l)
echo "$count SPIR-V modules"
[ "$count" -gt 0 ]

echo "== setup from made-up modules"
"$py" "$repo/tools/linux/make_fake_exefs.py" "$work/dump/exefs" >/dev/null
printf 'not an archive' >"$work/dump/romfs/bf2.ard"
rc=0
XC2_SITES="$work/nosites" "$py" "$root/tools/linux/setup.py" --install "$work/install" --dump "$work/dump" \
    >"$work/setup.log" 2>&1 || rc=$?
tail -n 25 "$work/setup.log"
if ! "$py" - "$work/install/setup/status.json" <<'PY'
import json, sys
steps = {s['name']: s['state'] for s in json.load(open(sys.argv[1]))['steps']}
print(steps)
wrong = [name for name in ('ingest', 'build', 'translator', 'settings') if steps.get(name) != 'done']
if wrong:
    sys.exit('these steps did not finish: ' + ', '.join(wrong))
PY
then
    echo "== the errors of setup.log, each once"
    grep -E 'error:|undefined reference|undefined symbol|^ *ld(\.lld)?: ' "$work/install/setup/setup.log" \
        | sed "s#$root/##g" | awk '!seen[$0]++' | cut -c1-260 | head -50
    exit 1
fi

echo "== the built game starts"
"$work/install/xc2_boot" --help >"$work/boot.log" 2>&1 || true
cat "$work/boot.log"
grep -q 'usage: xc2_boot' "$work/boot.log"
echo "== passed (the shader step cannot pass without game data: setup ended with $rc)"
