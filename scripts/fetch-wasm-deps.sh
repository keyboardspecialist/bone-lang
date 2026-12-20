#!/usr/bin/env bash
# Fetch the pinned Wasm backend dependency: the Wasmtime 49.0.1 C API release
# archive for this host.
#
#   scripts/fetch-wasm-deps.sh [DEST_DIR]      (default: <repo>/.deps/wasm)
#
# The archive is checked against a pinned SHA-256 before it is unpacked to
# DEST_DIR/wasmtime-49.0.1. The matching CMake
# arguments are printed at the end. Supported hosts: Linux x86_64, macOS
# x86_64, macOS arm64.
set -euo pipefail

WASMTIME_VERSION=49.0.1

case "$(uname -s)-$(uname -m)" in
    Linux-x86_64)
        wasmtime_platform=x86_64-linux
        wasmtime_sha256=23673625780d920fad2d39550b533484c811ae52ed03bdf81d3abc34f68cb7de
        ;;
    Darwin-x86_64)
        wasmtime_platform=x86_64-macos
        wasmtime_sha256=749f3137b3e07a78a9ed0d07142ddc102825ed2eb6c03c343905e98be9a2c111
        ;;
    Darwin-arm64)
        wasmtime_platform=aarch64-macos
        wasmtime_sha256=5dd2eb69091572ff7d6cda38810dc63abd779e7de00025978541578931056de3
        ;;
    *)
        echo "fetch-wasm-deps: unsupported host $(uname -s) $(uname -m)" >&2
        exit 1
        ;;
esac

repo_root=$(cd "$(dirname "$0")/.." && pwd)
dest=${1:-"$repo_root/.deps/wasm"}
mkdir -p "$dest"
dest=$(cd "$dest" && pwd)

sha256_of() {
    if command -v sha256sum >/dev/null 2>&1; then
        sha256sum "$1" | cut -d' ' -f1
    else
        shasum -a 256 "$1" | cut -d' ' -f1
    fi
}

# fetch <name> <url> <sha256> <marker file inside the unpacked root>
fetch() {
    local name=$1 url=$2 expected=$3 marker=$4
    local root="$dest/$name" archive actual
    if [ -e "$root/$marker" ]; then
        echo "fetch-wasm-deps: $name already present"
        return
    fi
    archive="$dest/${url##*/}"
    echo "fetch-wasm-deps: downloading $url"
    curl --fail --silent --show-error --location --retry 3 --output "$archive" "$url"
    actual=$(sha256_of "$archive")
    if [ "$actual" != "$expected" ]; then
        echo "fetch-wasm-deps: SHA-256 mismatch for $archive" >&2
        echo "  expected $expected" >&2
        echo "  actual   $actual" >&2
        exit 1
    fi
    rm -rf "$root" "$root.partial"
    mkdir "$root.partial"
    tar -xf "$archive" -C "$root.partial" --strip-components=1
    mv "$root.partial" "$root"
    rm -f "$archive"
}

fetch "wasmtime-$WASMTIME_VERSION" \
    "https://github.com/bytecodealliance/wasmtime/releases/download/v$WASMTIME_VERSION/wasmtime-v$WASMTIME_VERSION-$wasmtime_platform-c-api.tar.xz" \
    "$wasmtime_sha256" include/wasmtime.h

echo "Configure with:"
echo "  -DBONE_ENABLE_WASM_BACKEND=ON"
echo "  -DBONE_WASMTIME_ROOT=$dest/wasmtime-$WASMTIME_VERSION"
