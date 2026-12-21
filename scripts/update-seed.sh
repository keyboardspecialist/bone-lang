#!/usr/bin/env bash
# Updates the seed, seed/compiler.wasm and seed/source.sha256
# (docs/design/bone-wasm-backend.md, section 7): the current seed builds
# compiler/ (A), A builds it (B) and B builds it (C); B must equal C byte for
# byte. B becomes the seed and the digest of the current sources
# (scripts/source-digest.sh) its digest. Commit the two files on their own,
# stating the seed's size. It also empties tests/seed-differs.txt, the list
# of the differences between the seed and the sources, which now agree;
# commit that next.
#
#   scripts/update-seed.sh [BONE]      (default: <repo>/build/bone)
#
# BONE is any `bone` that runs a module.
set -euo pipefail

repo=$(cd "$(dirname "$0")/.." && pwd)
bone=${1:-"$repo/build/bone"}
bone=$(cd "$(dirname "$bone")" && pwd)/$(basename "$bone")
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

# stage <compiler module> <name>: builds compiler/ with the module into
# $work/<name>.wasm, reading the sources below the repository.
stage() {
    local compiler=$1 name=$2 report
    mkdir "$work/$name"
    report=$(cd "$repo" && "$bone" run "$compiler" --dir=source=. --dir=prelude=prelude \
        "--dir=out=$work/$name" -- --build compiler)
    if [ "$report" != "@@ compiler built $(wc -c < "$work/$name/compiler.wasm" | tr -d ' ')" ]; then
        echo "update-seed: stage $name did not build compiler/:" >&2
        echo "$report" >&2
        exit 1
    fi
    mv "$work/$name/compiler.wasm" "$work/$name.wasm"
    echo "update-seed: $name: $(wc -c < "$work/$name.wasm" | tr -d ' ') bytes"
}

stage "$repo/seed/compiler.wasm" a
stage "$work/a.wasm" b
stage "$work/b.wasm" c
if ! cmp -s "$work/b.wasm" "$work/c.wasm"; then
    echo "update-seed: B and C differ, so the compiler is not at a fixed point" >&2
    exit 1
fi
cp "$work/b.wasm" "$repo/seed/compiler.wasm"
"$repo/scripts/source-digest.sh" > "$repo/seed/source.sha256"
grep '^#' "$repo/tests/seed-differs.txt" > "$work/differs"
cp "$work/differs" "$repo/tests/seed-differs.txt"
echo "update-seed: seed/compiler.wasm is $(wc -c < "$repo/seed/compiler.wasm" | tr -d ' ') bytes," \
    "$(gzip -9 < "$repo/seed/compiler.wasm" | wc -c | tr -d ' ') under gzip -9"
