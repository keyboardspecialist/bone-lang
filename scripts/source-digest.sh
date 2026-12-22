#!/usr/bin/env bash
# Prints the digest of the sources the seed is built from: the SHA-256 of a
# listing of compiler/'s `.bone` files and `bone.package`, but not those of the
# package compiler/embedded/, which the seed does not hold, and of
# prelude/prelude.bone, sorted by path in byte order, one line
# `<sha256>  <path>` each, as `sha256sum` prints them (docs/design/bone-wasm-backend.md,
# section 7). seed/source.sha256 holds the digest of the sources of
# seed/compiler.wasm.
#
#   scripts/source-digest.sh
set -euo pipefail

sha256_of() {
    if command -v sha256sum >/dev/null 2>&1; then
        sha256sum | cut -d' ' -f1
    else
        shasum -a 256 | cut -d' ' -f1
    fi
}

cd "$(dirname "$0")/.."
{
    find compiler -path compiler/embedded -prune -o \
        -type f \( -name '*.bone' -o -name bone.package \) -print
    echo prelude/prelude.bone
} | LC_ALL=C sort | while IFS= read -r path; do
    printf '%s  %s\n' "$(sha256_of < "$path")" "$path"
done | sha256_of
