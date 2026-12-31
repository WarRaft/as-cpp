#!/bin/sh
# angelscript/ made anew: AngelScript's SDK as it comes, then patches/ over
# it (what UjAPI's language has and the SDK's doesn't). Never edit
# angelscript/ by hand: change a patch, or make one more.
#   ./update.sh <sdk>           a new version put in (the SDK's folder: the
#                               one with angelscript/ and add_on/), tests run
#   ./update.sh --check <sdk>   whether angelscript/ is that SDK and patches/
# A patch that doesn't go on: nothing is changed, its rejects are shown.
set -eu
cd "$(dirname "$0")"
check=
[ "${1:-}" = --check ] && { check=1; shift; }
sdk=${1:?the SDK\'s folder}
[ -f "$sdk/angelscript/include/angelscript.h" ] && [ -d "$sdk/add_on" ] || { echo "$sdk: no angelscript/ and add_on/ in it" >&2; exit 1; }
[ -n "$check" ] || [ -z "$(git status --porcelain angelscript)" ] || { echo "angelscript/ has changes not committed" >&2; exit 1; }
new=$(mktemp -d)
trap 'rm -rf "$new"' EXIT
mkdir -p "$new/angelscript/source" "$new/angelscript/include" "$new/angelscript/add_on"
# The portable build: no assembly.
cp "$sdk"/angelscript/source/*.cpp "$sdk"/angelscript/source/*.h "$new/angelscript/source/"
cp "$sdk"/angelscript/include/*.h "$new/angelscript/include/"
for d in angelscript/add_on/*/; do
    a=$(basename "$d")
    mkdir "$new/angelscript/add_on/$a"
    find "$sdk/add_on/$a" -maxdepth 1 -type f ! -name 'scriptmathcomplex.*' -exec cp {} "$new/angelscript/add_on/$a/" \;
done
for l in "$sdk/../LICENSE.md" "$sdk/LICENSE.md"; do [ ! -f "$l" ] || { cp "$l" "$new/angelscript/LICENSE.md"; break; }; done
[ -f "$new/angelscript/LICENSE.md" ] || cp angelscript/LICENSE.md "$new/angelscript/"
bad=
for p in patches/*.patch; do
    if ! patch -d "$new" -p1 -F 2 --no-backup-if-mismatch < "$p" > "$new/said" 2>&1; then
        bad=1
        echo "$p doesn't go on:" >&2
        cat "$new/said" >&2
        find "$new" -name '*.rej' -exec cat {} \; -exec rm {} \; >&2
    fi
done
[ -z "$bad" ] || exit 1
if [ -n "$check" ]; then
    diff -r "$new/angelscript" angelscript && echo "angelscript/ is $sdk with patches/ over it"
    exit
fi
rm -r angelscript
cp -R "$new/angelscript" angelscript
grep 'define ANGELSCRIPT_VERSION_STRING' angelscript/include/angelscript.h
git status --short angelscript | tail -5
cargo test
