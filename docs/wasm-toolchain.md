# Wasm toolchain

The Wasm backend is optional. It uses two libraries through their C APIs:

- **Binaryen 129** builds, validates and serializes modules.
- **Wasmtime 49.0.1** executes modules (`bone run --wasm`, tests).

Both versions are checked exactly at configure time.

## Getting the libraries

Use the official release archives:

| Platform | Binaryen | Wasmtime C API |
| --- | --- | --- |
| macOS x86_64 | `binaryen-version_129-x86_64-macos.tar.gz` | `wasmtime-v49.0.1-x86_64-macos-c-api.tar.xz` |
| macOS arm64 | `binaryen-version_129-arm64-macos.tar.gz` | `wasmtime-v49.0.1-aarch64-macos-c-api.tar.xz` |
| Linux x86_64 | `binaryen-version_129-x86_64-linux.tar.gz` | `wasmtime-v49.0.1-x86_64-linux-c-api.tar.xz` |

from <https://github.com/WebAssembly/binaryen/releases/tag/version_129> and
<https://github.com/bytecodealliance/wasmtime/releases/tag/v49.0.1>. Unpack each
into its own directory, for example under `.deps/` (git-ignored). Each root must
contain `include/` and `lib/`; the Binaryen root also needs `bin/wasm-opt`.

## Configuring

```sh
cmake -S . -B build-wasm -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DBONE_ENABLE_WASM_BACKEND=ON \
  -DBONE_BINARYEN_ROOT=/absolute/path/to/binaryen-129 \
  -DBONE_WASMTIME_ROOT=/absolute/path/to/wasmtime-49.0.1
cmake --build build-wasm
ctest --test-dir build-wasm -j 8        # a Wasm build has no slow tests
```

Rules enforced by `cmake/BoneWasmDependencies.cmake`:

- Both roots must be absolute paths. Headers, libraries and `wasm-opt` are
  looked up only under those roots, never on `PATH` or in system locations.
- `wasm-opt --version` must report 129 and `wasmtime.h` must report 49.0.1.
- A small probe program is compiled, linked and run during configuration
  (Binaryen emits a module, Wasmtime runs it), so cross-compilation is not
  supported.

Without `BONE_ENABLE_WASM_BACKEND=ON` the compiler builds without either
library, and the Wasm commands report that the backend is disabled.

With it, the emitter (`src/wasm_emit*.c`, the only code that calls Binaryen)
is built as a separate module, `libbone_wasm_emit.so`, next to the `bone`
executable, and `bone` loads it only when it emits Wasm (`bone build`,
`--wasm`). Loading Binaryen takes about 150 ms when it is linked into an
executable, so this keeps `bone check`, interpreter runs and runs of a built
module (which need only Wasmtime, linked into `bone`) as fast as in a build
without the backend. Keep the module next to `bone`; without it the Wasm
commands that emit say they cannot load it.
