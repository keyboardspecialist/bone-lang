# Tests

Tests are plain CTest tests: CMake and Python scripts that drive the `bone`
binary. There is no wrapper or runner; `ctest` runs each test command
directly and a test passes when it exits 0. The compiler's own unit tests are
the `test` blocks of `compiler/` (`compiler_tests`).

## Build

Requires a C17 compiler, a current CMake (3.20 or newer), Ninja, Python 3
(used by the program corpus runner, `tests/programs/run.py`) and Wasmtime
49.0.1's C API, which every build needs. `scripts/fetch-wasm-deps.sh`
downloads the pinned release archive (SHA-256 checked) into `.deps/wasm` and
prints the configure argument. Useful options: `-DBONE_ENABLE_WERROR=ON`,
`-DBONE_ENABLE_SANITIZERS=ON`.

```sh
scripts/fetch-wasm-deps.sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DBONE_WASMTIME_ROOT="$PWD/.deps/wasm/wasmtime-49.0.1"
cmake --build build
```

## Run

```sh
ctest --test-dir build -j 8                      # everyday run
ctest --test-dir build -R '^programs_wasm$' --output-on-failure   # one test
```

Tests time out after 120 s (180 s with sanitizers; 900 s for the corpus and
the Bone-program scripts). `ctest -N` lists them.

## The bootstrap

The build bootstraps the compiler in Bone (`compiler/README.md`, stage 6):
`bone_bootstrap` runs `seed/compiler.wasm` on `compiler/` to build A
(`build/bootstrap/a.wasm`), and A builds E (`e.wasm`) from
`compiler/embedded/`; `bone` embeds E, which builds every module. For the
tests A also builds B (`b.wasm`) from `compiler/`, the compiler as a program
that `bone run` runs. `bootstrap_fixed_point` builds `compiler/` with
`bone build` (E builds C) and requires C = B byte for byte;
`host_capabilities` checks that the capabilities `compiler/host.bone`
declares are served to E and to no other module;
`bootstrap_seed` requires A = seed when `seed/source.sha256` is the digest
of the current sources (`scripts/source-digest.sh`), and is skipped
otherwise. After a change to `compiler/` or the prelude that the seed must
know, `scripts/update-seed.sh build/bone` updates the seed, to be
committed on its own.

The scripts that run Bone programs build them once and run the modules.
`wasm_backend_config_rejections` checks that configuring without Wasmtime,
with a missing Wasmtime root or with a wrong Wasmtime version fails.

## Program corpus

`tests/programs/` is the language-behavior test: each directory with a
`case.json` is a small Bone package plus the runs to make of it (program
arguments, `--config` pairs, limits) and the stdout, stderr and exit
status each run must produce. `tests/programs/run.py` (Python 3, standard
library only) drives it, running cases in parallel:

```sh
python3 tests/programs/run.py --bone build/bone              # check every case
python3 tests/programs/run.py --bone build/bone --update     # re-record expectations
python3 tests/programs/run.py --bone build/bone arith_add    # selected cases
```

Each program is built once by the compiler `bone` embeds, and every `run`
of it executes the module; `check`, `fmt` and `test` runs are made from the
source. Every run must produce the expected outputs byte for byte. CTest
runs the corpus as `programs_wasm`. It uses one worker per logical core (`BONE_TEST_JOBS`) and tells CTest so through
the test's `PROCESSORS` property, so `ctest -j` does not oversubscribe the
machine.

`programs_js_host` (registered when CMake finds `node`)
runs some cases' built modules under Node through the JavaScript host
`host/bone.mjs` and holds them to the same expectations
(`tests/programs/js_host.py`, which lists the cases; `js_host.mjs` gives the
JavaScript values for runs whose arguments are written Bone values). It also
runs `examples/wasm_account`. Node before 16 is given
`--experimental-wasm-bigint`.

`lexer_example` counts the tokens of a 1 MB input with `examples/lexer`,
which uses the lexer of `compiler/`, and prints the time it takes
(`tests/lexer_example.py`). `lexer_example_tests` runs the
example's own tests.

### Recorded verdicts

`compiler_front_end` and `compiler_checks` hold the front end of `compiler/`
to verdicts recorded in `tests/verdicts/`: what `bone fmt` makes of every
file of the corpus, the examples and the prelude and of two cut copies of
each, and every error `bone check` reports on every file and package of the
corpus and of five altered copies of it (`tests/corpus.py` makes the
copies; `tests/recorded.py` describes the format).

The C front end recorded them before it was deleted, so they are a second
implementation's opinion, and the only one left. They stay so by three
rules:

- A line `@ UNIT …` is C's word. A verdict that is no longer C's is written
  `@REASON UNIT …`, and `tests/verdicts/reasons.txt` explains the reason,
  one line each. The tests print how many verdicts are C's and how many are
  amended for each reason.
- Only `tests/amend_verdicts.py` writes a verdict, and only for a reason that
  `reasons.txt` already explains. No test and no build runs it: a
  difference fails.
- What it writes is what the compiler says, which proves nothing until
  someone has read it. Review the change to `tests/verdicts/` line by line
  against the specification, and commit it with the change that caused it
  and nothing else.

So to change what the front end says, change the specification and the
compiler, write the reason's line, and run

```sh
python3 tests/amend_verdicts.py --bone build/bone --reason NAME
```

A program added to the corpus, or changed, takes the reason `corpus`.

`compiler/` has no recorded verdicts: its files change with every change to
the compiler, so a recording of them would be written anew by the compiler
each time and check nothing. The seed is their second opinion.

### The seed as a second opinion

`build/bone_seed` is `bone` with the seed embedded in place of the current
compiler: an older build of the same compiler, from older sources.
`programs_seed` runs the program corpus with it against the same expected
outputs as `programs_wasm`, and `seed_diagnostics` compares what the two
say of `compiler/`, as it is and altered. Where a change since the last seed
is meant to make them differ, `tests/seed-differs.txt` names the case or the
unit and says why (`tests/seed_differs.py` describes it);
`scripts/update-seed.sh` empties the list. A change to what `bone` asks of
the compiler it embeds needs a new seed at once, since `bone_seed` asks the
same of the seed. The seed is `compiler/` as a program, so `bone_seed` resolves
the paths of dependencies as text: a case that reaches a package through a
symbolic link belongs in `cli_package_symbolic_links`, not in the corpus.

`compiler_tests` runs the package's own tests.

### Fuzzing

`tests/fuzz_compiler.py` makes broken programs out of the corpus and gives
them to the compiler, which must reject or build each one, never fail on it.
Input I of seed S is always the same, so a failure can be made again.
`compiler_fuzz` runs 500 inputs; CI's `fuzz-smoke` runs more with the host
under ASan and UBSan. A failing input is written to `fuzz-failures/`; keep it
as a case of the program corpus once it is fixed.

`json_example` formats a generated 4 MB JSON document with
`examples/json`, a JSON reader and formatter written in Bone, and requires
exactly the output of Python's `json.dumps(..., indent=2,
ensure_ascii=False)` (`tests/json_example.py`). The corpus case
`example_json` runs the example on small files, valid and not, through
`bone run` and the JavaScript host, and runs its tests.

The scripts that run a Bone program many times share `tests/bone_runs.py`:
they build the program once and run its module, pass up to 250 inputs to a
run in batches of about the same size, and run in `BONE_TEST_JOBS` worker
processes, which they tell CTest through `PROCESSORS`.

To add a case, create the directory with its `.bone` files and a `case.json`
naming the runs (the format is described at the top of `run.py`), run
`run.py --update <case>` and `tests/amend_verdicts.py --reason corpus`, and
review the recorded expectations. A run with `"command": "check"` or `"fmt"` runs
`bone check` or `bone fmt --stdout` instead of `bone run`, for a program
that is rejected or a layout that is formatted; it has no WebAssembly
counterpart.

## Adding a test

All registration is in the top-level `CMakeLists.txt`.

- **CLI test:** write a CMake script that runs `${BONE_EXECUTABLE}` with
  `execute_process` and calls `message(FATAL_ERROR ...)` on a mismatch, then
  register it with `bone_add_test(<name> LABELS cli COMMAND ${CMAKE_COMMAND}
  -DBONE_EXECUTABLE=$<TARGET_FILE:bone> ... -P <script>)`. See
  `tests/check_invalid.cmake` for a small example.
- Keep a test fast: a test that runs a Bone program many times builds it
  once and reuses the module, and runs independent work in parallel
  (`tests/bone_runs.py`).

Stress baselines live in `tests/stress/` (see its README).

`tests/diff_cli/selection.py` runs `bone diff` on the twenty recorded changes of
`experiments/contract-review-3` with and without `--every-function`, which runs
every function, and fails when a report differs: the functions `bone diff`
leaves out must not change it. It takes minutes, so CI's Linux job runs it after
the suite.
