# Working on Sol

Sol is an experimental language and a C17 compiler. The goal of current work is
in [ROADMAP.md](ROADMAP.md): ordinary Sol programs run in the interpreter and
compile to WebAssembly with identical behavior.

## Priorities

1. Working programs over process. A change is done when the behavior works,
   has a test, and the fast suite passes. No receipts, evidence indexes,
   cursors, or sign-off documents.
2. The interpreter (`src/interpreter.c`) defines the semantics. The Wasm backend
   must agree with it; the program corpus in `tests/programs/` checks that.
3. Prefer deleting code to guarding it. Do not add validators that re-derive
   what a builder just built, test hooks in production code, or tests that pin
   internal counters, allocation counts, or output hashes.

## Build and test

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug -DSOL_ENABLE_WERROR=ON
cmake --build build
ctest --test-dir build -LE slow -j 8
```

The Wasm backend needs Binaryen and Wasmtime; see
[docs/wasm-toolchain.md](docs/wasm-toolchain.md). Run the whole fast suite in
both the default and the Wasm-enabled build before committing.

## Tests

- Language behavior belongs in `tests/programs/`: a small Sol program plus its
  expected output, run through both the interpreter and the Wasm backend.
- Compiler-internal behavior (diagnostics, a specific pass) belongs in the C
  unit tests under `tests/`.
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
| `src/`, `include/sol/` | Compiler: lexer, parser, checks, typed IR, interpreter, Wasm backend, CLI |
| `tests/` | C unit tests, CLI tests, program corpus |
| `examples/` | Complete Sol programs |
| `docs/` | Language specification source and backend documentation |
| `schemas/` | JSON schemas for `sol inspect` output (a debugging aid, not a versioned interface) |
| `fuzz/` | libFuzzer targets |
