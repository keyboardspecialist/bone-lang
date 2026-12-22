# Working on Bone

Bone is an experimental language whose compiler is written in Bone
(`compiler/`). The C in `src/` is only the host: the command line and the
Wasmtime embedding that runs the compiler and the modules it builds. The goal
of current work is in [ROADMAP.md](ROADMAP.md).

## Priorities

1. Working programs over process. A change is done when the behavior works,
   has a test, and the fast suite passes. No receipts, evidence indexes,
   cursors, or sign-off documents.
2. The specification is the only rulebook. The expected outputs of
   `tests/programs/` and the verdicts in `tests/verdicts/` follow it, and
   change only on purpose (`tests/README.md`, "Recorded verdicts").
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
  expected output, built and run as a WebAssembly module.
- A diagnostic belongs there too, as a `check` run of a program that is
  rejected; what no program shows belongs in the tests of `compiler/`.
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
| `compiler/` | The compiler, a Bone package: lexer, parser, checks, typed IR, back end, formatter, contract tools |
| `prelude/` | The standard prelude, in Bone |
| `src/` | The host, in C: the command line, and what runs modules with Wasmtime |
| `seed/` | The compiler module every build starts from |
| `host/` | JavaScript host for built modules (`bone.mjs`) |
| `tests/` | Program corpus, recorded verdicts, CLI tests, fuzzer |
| `examples/` | Complete Bone programs |
| `docs/` | Language specification source and backend documentation |
