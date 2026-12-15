#!/usr/bin/env bash
# Fetch the pinned Wasm backend dependencies: the Binaryen 129 release archive
# and the Wasmtime 49.0.1 C API release archive for this host.
#
#   scripts/fetch-wasm-deps.sh [DEST_DIR]      (default: <repo>/.deps/wasm)
#
# Each archive is checked against a pinned SHA-256 before it is unpacked to
# DEST_DIR/binaryen-129 and DEST_DIR/wasmtime-49.0.1. The matching CMake
# arguments are printed at the end. Supported hosts: Linux x86_64, macOS
# x86_64, macOS arm64.
set -euo pipefail

BINARYEN_VERSION=129
WASMTIME_VERSION=49.0.1

case "$(uname -s)-$(uname -m)" in
    Linux-x86_64)
        binaryen_platform=x86_64-linux
        binaryen_sha256=50b9fa62b9abea752da92ec57e0c555fee578760cd237c40107957715d2976ba
        wasmtime_platform=x86_64-linux
        wasmtime_sha256=23673625780d920fad2d39550b533484c811ae52ed03bdf81d3abc34f68cb7de
        ;;
    Darwin-x86_64)
        binaryen_platform=x86_64-macos
        binaryen_sha256=cc38897d3d93c968f24819fae210e04afd0146d0e2467e307207ea7e798a59b9
        wasmtime_platform=x86_64-macos
        wasmtime_sha256=749f3137b3e07a78a9ed0d07142ddc102825ed2eb6c03c343905e98be9a2c111
        ;;
    Darwin-arm64)
        binaryen_platform=arm64-macos
        binaryen_sha256=d1bb014775ca3002506712b81b4406d126ff6845e8b2f343bc2696a1a88b7117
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

fetch "binaryen-$BINARYEN_VERSION" \
    "https://github.com/WebAssembly/binaryen/releases/download/version_$BINARYEN_VERSION/binaryen-version_$BINARYEN_VERSION-$binaryen_platform.tar.gz" \
    "$binaryen_sha256" include/binaryen-c.h
fetch "wasmtime-$WASMTIME_VERSION" \
    "https://github.com/bytecodealliance/wasmtime/releases/download/v$WASMTIME_VERSION/wasmtime-v$WASMTIME_VERSION-$wasmtime_platform-c-api.tar.xz" \
    "$wasmtime_sha256" include/wasmtime.h

if [ "$(uname -s)" = Linux ]; then
    echo "fetch-wasm-deps: note: the Linux Binaryen archive ships only a static" >&2
    echo "  C++ libbinaryen.a; the Bone Wasm build has only been verified on macOS." >&2
fi

echo "Configure with:"
echo "  -DBONE_ENABLE_WASM_BACKEND=ON"
echo "  -DBONE_BINARYEN_ROOT=$dest/binaryen-$BINARYEN_VERSION"
echo "  -DBONE_WASMTIME_ROOT=$dest/wasmtime-$WASMTIME_VERSION"
