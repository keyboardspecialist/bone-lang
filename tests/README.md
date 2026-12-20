# Tests

Tests are plain CTest tests: C executables under `tests/*_tests.c` and CMake
scripts that drive the `bone` binary. There is no wrapper or runner; `ctest`
runs each test command directly and a test passes when it exits 0.

## Build

Requires a C17 compiler, a current CMake (3.20 or newer), Ninja, and Python 3
(used by the program corpus runner, `tests/programs/run.py`). Useful options:
`-DBONE_ENABLE_WERROR=ON`, `-DBONE_ENABLE_SANITIZERS=ON`.

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build
```

## Run

```sh
ctest --test-dir build -LE slow -j 8            # everyday run
ctest --test-dir build -R '^interpreter$' --output-on-failure   # one test
build/bone_interpreter_tests                     # or run the executable directly
```

Every test has labels:

| Label  | Meaning |
|--------|---------|
| `unit` | C tests of the compiler library (front end, IR, interpreter, ...) |
| `cli`  | CMake scripts that run `bone` and check exit codes and output |
| `wasm` | Needs the Wasm backend; only registered in a Wasm build |
| `slow` | Tests that take minutes in a Debug build: in a build without the Wasm backend, the scripts that interpret a Bone program many times (`lexer_example`, `json_example`, `compiler_front_end`, `compiler_checks`); a Wasm build has none |

Non-slow tests time out after 120 s (180 s with sanitizers; 900 s for the
corpus and the Bone-program scripts), slow tests after 1800 s. `ctest -N -L <label>` lists what a label selects.

## Wasm backend tests

The Wasm backend is optional and needs only Wasmtime 49.0.1's C API.
`scripts/fetch-wasm-deps.sh` downloads the pinned release archive (SHA-256
checked) into `.deps/wasm` and prints the configure arguments:

```sh
scripts/fetch-wasm-deps.sh
cmake -S . -B build-wasm -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DBONE_ENABLE_WASM_BACKEND=ON \
  -DBONE_WASMTIME_ROOT="$PWD/.deps/wasm/wasmtime-49.0.1"
cmake --build build-wasm
ctest --test-dir build-wasm -LE slow -j 8
```

The build bootstraps the compiler in Bone (`compiler/README.md`, stage 6):
`bone_bootstrap` runs `seed/compiler.wasm` on `compiler/` to build A
(`build-wasm/bootstrap/a.wasm`), A builds B (`b.wasm`), and `bone` embeds B,
which builds every module. `bootstrap_fixed_point` builds `compiler/` with
`bone build` (B builds C) and requires C = B byte for byte;
`bootstrap_seed` requires A = seed when `seed/source.sha256` is the digest
of the current sources (`scripts/source-digest.sh`), and is skipped
otherwise. After a change to `compiler/` or the prelude that the seed must
know, `scripts/update-seed.sh build-wasm/bone` updates the seed, to be
committed on its own.

A Wasm build has no `slow` tests: the scripts that run Bone programs build
them once and run the modules. `wasm_backend_config_rejections` checks that configuring with a
missing Wasmtime root or a wrong Wasmtime version fails.

## Program corpus

`tests/programs/` is the language-behavior test: each directory with a
`case.json` is a small Bone package plus the runs to make of it (program
arguments, `--config` pairs, limits) and the stdout, stderr and exit
status each run must produce. `tests/programs/run.py` (Python 3, standard
library only) drives it, running cases in parallel:

```sh
python3 tests/programs/run.py --bone build/bone              # check `bone run`
python3 tests/programs/run.py --bone build-wasm/bone --wasm  # and `bone run --wasm`, `bone test --wasm`
python3 tests/programs/run.py --bone build/bone --update     # re-record expectations
python3 tests/programs/run.py --bone build/bone arith_add    # selected cases
```

With `--wasm` every run is also executed through the Wasm backend, each
program built once by the compiler `bone` embeds, and must match the
interpreter byte for byte; a `test` run's explanation of a false test comes
from the module of tests. CTest runs the corpus as `programs_interpreter`
(label `cli`) in a build without the Wasm backend. A Wasm build runs
`programs_wasm` (labels `cli wasm`) instead, since it checks every
interpreter run against the expected outputs as well. Each
uses one worker per logical core (`BONE_TEST_JOBS`) and tells CTest so through
the test's `PROCESSORS` property, so `ctest -j` does not oversubscribe the
machine.

`programs_js_host` (labels `cli wasm`, registered when CMake finds `node`)
runs some cases' built modules under Node through the JavaScript host
`host/bone.mjs` and holds them to the same expectations
(`tests/programs/js_host.py`, which lists the cases; `js_host.mjs` gives the
JavaScript values for runs whose arguments are written Bone values). It also
runs `examples/wasm_account`. Node before 16 is given
`--experimental-wasm-bigint`.

`lexer_example` (label `cli`, and `slow` without the Wasm backend) lexes every `.bone` file of the corpus and
the examples with `examples/lexer`, which counts tokens with the Bone lexer
of `compiler/`, and with the C lexer (`tests/lexer_counts.c`), and requires
the same number of tokens of each kind; it then lexes a 1 MB input and prints
the time it takes (`tests/lexer_example.py`). In a Wasm build the example is
built once and its module does this, and the interpreter lexes one file;
otherwise the interpreter does all of it. `lexer_example_tests` runs the
example's own tests.

`compiler_front_end` runs the Bone front end of `compiler/` over every
`.bone` file of the corpus, the examples, the prelude and `compiler/` itself,
and over two altered copies of each (its middle line dropped; cut after two
thirds of its lines). Where `bone fmt` formats a file, the Bone parser's
tree, printed back as source, must be exactly what `bone fmt` prints; where
it rejects one, the errors must agree in code, line, column and message
(`tests/compiler_front_end.py`). `compiler_checks` compares the Bone
resolver and type checker with the C compiler's diagnostics and with the
references and types `bone inspect` lists, on the corpus and altered copies
(`tests/compiler_checks.py`, with the rules of each comparison in
`tests/compiler_resolver.py` and `tests/compiler_typecheck.py`). Both run
B, the compiler module the build bootstraps (labels `cli wasm`), and exist
only in a Wasm build: the compiler is never
run in the interpreter, which takes minutes a run. `compiler_tests` runs
the package's own tests.

`json_example` (label `cli`, and `slow` without the Wasm backend) formats a generated 4 MB JSON document with
`examples/json`, a JSON reader and formatter written in Bone, and requires
exactly the output of Python's `json.dumps(..., indent=2,
ensure_ascii=False)` (`tests/json_example.py`). In a Wasm build the module
formats the 4 MB document and the interpreter one a 16th of the size;
otherwise the interpreter formats the 4 MB one. The corpus case
`example_json` runs the example on small files, valid and not, in every back
end and the JavaScript host, and runs its tests.

The scripts that run a Bone program many times share `tests/bone_runs.py`:
they build the program once and run its module, pass up to 250 inputs to a
run in batches of about the same size, and run in `BONE_TEST_JOBS` worker
processes, which they tell CTest through `PROCESSORS`.

To add a case, create the directory with its `.bone` files and a `case.json`
naming the runs (the format is described at the top of `run.py`), run
`run.py --update <case>`, and review the recorded expectations.

## Adding a test

All registration is in the top-level `CMakeLists.txt`.

- **C test:** create `tests/<name>_tests.c` with an ordinary `main` that
  returns non-zero on failure, then add `bone_add_c_test(<name> LABELS unit)`.
  The executable is `bone_<name>_tests`; `BONE_TEST_SOURCE_DIR` is defined as
  the repository root.
- **CLI test:** write a CMake script that runs `${BONE_EXECUTABLE}` with
  `execute_process` and calls `message(FATAL_ERROR ...)` on a mismatch, then
  register it with `bone_add_test(<name> LABELS cli COMMAND ${CMAKE_COMMAND}
  -DBONE_EXECUTABLE=$<TARGET_FILE:bone> ... -P <script>)`. See
  `tests/check_invalid.cmake` for a small example.
- Keep a test fast: a test that runs a Bone program many times builds it
  once and reuses the module, and runs independent work in parallel
  (`tests/bone_runs.py`). Add `slow` to `LABELS` only if it still takes
  minutes.

C tests link `bone_compiler`, the same library the `bone` binary links; it has
no test hooks. Stress baselines live in `tests/stress/` (see its README) and
libFuzzer targets in `fuzz/`.
