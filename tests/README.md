# Tests

Tests are plain CTest tests: C executables under `tests/*_tests.c` and CMake
scripts that drive the `sol` binary. There is no wrapper or runner; `ctest`
runs each test command directly and a test passes when it exits 0.

## Build

Requires a C17 compiler, a current CMake (3.20 or newer), Ninja, and Python 3
(used by the program corpus runner, `tests/programs/run.py`). Useful options:
`-DSOL_ENABLE_WERROR=ON`, `-DSOL_ENABLE_SANITIZERS=ON`.

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build
```

## Run

```sh
ctest --test-dir build -LE slow -j 8            # everyday run, a few seconds
ctest --test-dir build -R '^interpreter$' --output-on-failure   # one test
build/sol_interpreter_tests                     # or run the executable directly
```

Every test has labels:

| Label  | Meaning |
|--------|---------|
| `unit` | C tests of the compiler library (front end, IR, interpreter, ...) |
| `cli`  | CMake scripts that run `sol` and check exit codes and output |
| `wasm` | Needs the Wasm backend; only registered in a Wasm build |
| `slow` | Added to tests that take more than about 10 s in a Debug build; only `run_cli` and `programs_wasm_optimized` in a Wasm build |

Non-slow tests time out after 120 s (180 s with sanitizers), slow tests after
1800 s. `ctest -N -L <label>` lists what a label selects.

## Wasm backend tests

The Wasm backend is optional and needs Binaryen 129 and Wasmtime 49.0.1.
`scripts/fetch-wasm-deps.sh` downloads the pinned release archives (SHA-256
checked) into `.deps/wasm` and prints the configure arguments:

```sh
scripts/fetch-wasm-deps.sh
cmake -S . -B build-wasm -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DSOL_ENABLE_WASM_BACKEND=ON \
  -DSOL_BINARYEN_ROOT="$PWD/.deps/wasm/binaryen-129" \
  -DSOL_WASMTIME_ROOT="$PWD/.deps/wasm/wasmtime-49.0.1"
cmake --build build-wasm
ctest --test-dir build-wasm -L wasm -LE slow -j 8
```

In a Wasm build `run_cli` is `slow`, because every `sol` launch loads the Wasm
libraries. `wasm_backend_config_rejections` checks that configuring with a
missing dependency root or a wrong Binaryen or Wasmtime version fails.

## Program corpus

`tests/programs/` is the language-behavior test: each directory with a
`case.json` is a small Sol package plus the runs to make of it (program
arguments, `--config` pairs, limits) and the stdout, stderr and exit
status each run must produce. `tests/programs/run.py` (Python 3, standard
library only) drives it, running cases in parallel:

```sh
python3 tests/programs/run.py --sol build/sol              # check `sol run`
python3 tests/programs/run.py --sol build-wasm/sol --wasm  # and `sol run --wasm`
python3 tests/programs/run.py --sol build-wasm/sol --wasm-optimized  # and `sol run --wasm -O`
python3 tests/programs/run.py --sol build/sol --update     # re-record expectations
python3 tests/programs/run.py --sol build/sol arith_add    # selected cases
```

With `--wasm` every run is also executed through the Wasm backend and must
match the interpreter byte for byte. `wasm-unsupported.txt` lists the cases
the backend cannot compile yet; each must be rejected with `SOL-WASM-001`, and
a listed case that starts working fails the run until it is removed, so the
list only shrinks. CTest runs the corpus as `programs_interpreter` (label
`cli`) in a build without the Wasm backend. A Wasm build runs `programs_wasm`
(labels `cli wasm`) instead, since it checks every interpreter run as well, and
`programs_wasm_optimized` (`--wasm-optimized`: the same comparison for
`sol run --wasm -O` and `sol test --wasm -O`; labels `cli wasm slow`). Each
uses one worker per logical core (`SOL_TEST_JOBS`) and tells CTest so through
the test's `PROCESSORS` property, so `ctest -j` does not oversubscribe the
machine.

`programs_js_host` (labels `cli wasm`, registered when CMake finds `node`)
runs some cases' built modules under Node through the JavaScript host
`host/sol.mjs` and holds them to the same expectations
(`tests/programs/js_host.py`, which lists the cases; `js_host.mjs` gives the
JavaScript values for runs whose arguments are written Sol values). It also
runs `examples/wasm_account`. Node before 16 is given
`--experimental-wasm-bigint`.

To add a case, create the directory with its `.sol` files and a `case.json`
naming the runs (the format is described at the top of `run.py`), run
`run.py --update <case>`, and review the recorded expectations.

## Adding a test

All registration is in the top-level `CMakeLists.txt`.

- **C test:** create `tests/<name>_tests.c` with an ordinary `main` that
  returns non-zero on failure, then add `sol_add_c_test(<name> LABELS unit)`.
  The executable is `sol_<name>_tests`; `SOL_TEST_SOURCE_DIR` is defined as
  the repository root.
- **CLI test:** write a CMake script that runs `${SOL_EXECUTABLE}` with
  `execute_process` and calls `message(FATAL_ERROR ...)` on a mismatch, then
  register it with `sol_add_test(<name> LABELS cli COMMAND ${CMAKE_COMMAND}
  -DSOL_EXECUTABLE=$<TARGET_FILE:sol> ... -P <script>)`. See
  `tests/check_invalid.cmake` for a small example.
- Add `slow` to `LABELS` if the test takes more than about 10 s.

C tests link `sol_compiler`, the same library the `sol` binary links; it has
no test hooks. Stress baselines live in `tests/stress/` (see its README) and
libFuzzer targets in `fuzz/`.
