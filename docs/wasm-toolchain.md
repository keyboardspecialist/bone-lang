# Wasm toolchain

Every build needs one library through its C API:

- **Wasmtime 49.0.1** runs modules: the seed and the compiler modules it
  bootstraps (`compiler/README.md`, "Bootstrapping"), and the modules they build
  (`bone run`, `bone test`).

The version is checked exactly at configure time. The modules themselves
are written by the compiler in Bone (`compiler/`), which `bone` embeds.

## Getting the library

Use the official release archive:

| Platform | Wasmtime C API |
| --- | --- |
| macOS x86_64 | `wasmtime-v49.0.1-x86_64-macos-c-api.tar.xz` |
| macOS arm64 | `wasmtime-v49.0.1-aarch64-macos-c-api.tar.xz` |
| Linux x86_64 | `wasmtime-v49.0.1-x86_64-linux-c-api.tar.xz` |

from <https://github.com/bytecodealliance/wasmtime/releases/tag/v49.0.1>, or
run `scripts/fetch-wasm-deps.sh`, which checks its SHA-256. Unpack it into a
directory, for example under `.deps/` (git-ignored); the root must contain
`include/` and `lib/`.

## Configuring

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DBONE_WASMTIME_ROOT=/absolute/path/to/wasmtime-49.0.1
cmake --build build
ctest --test-dir build -j 8
```

Rules enforced by `cmake/BoneWasmDependencies.cmake`:

- The root must be given: configuring without `BONE_WASMTIME_ROOT` is an
  error.
- The root must be an absolute path. Headers and the library are looked up
  only under it, never on `PATH` or in system locations.
- `wasmtime.h` must report 49.0.1.
- A small probe program is compiled, linked and run during configuration
  (Wasmtime validates, instantiates and calls a module), so
  cross-compilation is not supported.

The build runs the bootstrap: `bone_bootstrap`, a `bone` without a
compiler module, runs `seed/compiler.wasm` on `compiler/` to build A, A
builds E from `compiler/embedded/`, `bone_serialize_compiler` writes
Wasmtime's compilation of E, and
`bone` embeds E and that compilation, so a build does not compile E again
unless the engine refuses the embedded compilation (another processor, for
example).
