# Working on Bone

Bone is an experimental language and a C17 compiler. The goal of current work is
in [ROADMAP.md](ROADMAP.md): ordinary Bone programs run in the interpreter and
compile to WebAssembly with identical behavior.

## Priorities

1. Working programs over process. A change is done when the behavior works,
   has a test, and the fast suite passes. No receipts, evidence indexes,
   cursors, or sign-off documents.
2. Until the Bone compiler bootstraps, the interpreter (`src/interpreter.c`)
   defines the semantics. The Wasm backend must agree with it; the program
   corpus in `tests/programs/` checks that. After the bootstrap, the
   specification and the corpus's expected outputs are the reference.
3. Prefer deleting code to guarding it. Do not add validators that re-derive
   what a builder just built, test hooks in production code, or tests that pin
   internal counters, allocation counts, or output hashes.

## Build and test

```sh
scripts/fetch-wasm-deps.sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug -DBONE_ENABLE_WERROR=ON \
  -DBONE_WASMTIME_ROOT="$PWD/.deps/wasm/wasmtime-49.0.1"
cmake --build build
ctest --test-dir build -j 8
```

Every build needs Wasmtime, and nothing else (the build bootstraps the
compiler in Bone from `seed/compiler.wasm`; update the seed with
`scripts/update-seed.sh`, in a commit of its own); see
[docs/wasm-toolchain.md](docs/wasm-toolchain.md). Run the whole suite before
committing.

## Tests

- Language behavior belongs in `tests/programs/`: a small Bone program plus its
  expected output, run through both the interpreter and the Wasm backend.
- Compiler-internal behavior (diagnostics, a specific pass) belongs in the C
  unit tests under `tests/`.
- A test that runs a Bone program many times builds it once and reuses the
  module, and independent runs go in parallel (`tests/bone_runs.py`).
- Assert behavior a user could observe. Avoid assertions that break when the
  implementation is refactored without changing behavior.

## Changes

- Keep commits focused, with a message that says what changed and why.
- Work on a branch; do not push or rewrite `master` without being asked.
- Update `docs/` and the README in the same change when behavior changes.
- A language-design change (new syntax, changed semantics) needs the owner's
  agreement before it lands; record the decision in `docs/specification.typ`.

## Layout

| Path | Contents |
| --- | --- |
| `src/`, `include/bone/` | Compiler: lexer, parser, checks, typed IR, interpreter, Wasm backend, CLI |
| `host/` | JavaScript host for built modules (`bone.mjs`) |
| `tests/` | C unit tests, CLI tests, program corpus |
| `examples/` | Complete Bone programs |
| `docs/` | Language specification source and backend documentation |
| `fuzz/` | libFuzzer targets |
