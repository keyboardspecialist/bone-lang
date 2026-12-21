# Design: retiring the C front end and the interpreter

Status: decided by the owner on 2026-12-20, with every recommendation of
section 8 accepted, the language freeze from stage 1 to stage 6 included.
Stages 0 to 6 have landed: the only C left is the host. Stage 7, the probes,
is open, and with it 6.4; so are the specification's listings as cases
(6.6). What follows is the plan as it was decided; [tests/README.md](../../tests/README.md)
describes the checks of section 6 as they are. It plans
stage 7 of [bone-wasm-backend.md](bone-wasm-backend.md) (section 9) under
section 10, items 5 and 6: the C front end and the interpreter are deleted,
`check`, `fmt` and `inspect` run on the embedded compiler, and what only the
interpreter tests moves to WebAssembly or is dropped. Measurements are from
`26c20984` on macOS x86-64 (i9-9900K, 16 threads), Release build, median of
five runs.

## 1. Summary

After the bootstrap, `bone` holds two compilers: the C one (about 53,000
of the 61,000 lines of `src/`, with the interpreter and the contract tools)
and B, the compiler of `compiler/` that `bone` embeds. Every command but
`build`, `run --wasm`, `test --wasm` and running a `.wasm` file uses only
the C compiler, and those use both: C for the diagnostics, then B for the
module.

The plan:

1. Wasmtime becomes a requirement of every build (section 5, stage 0).
2. Before anything is deleted, what the C compiler knows that the corpus does
   not is written down as expected outputs: the cases of the C unit tests and
   the verdicts on the altered copies that `compiler_checks` makes (stage 1).
3. `check`, `fmt`, `run` and `test` move to B one at a time (stages 2 to
   4).
4. The contract tools are ported to Bone as entry points of B (stage 5).
   Their runs of functions on generated inputs (`--evidence`, the behavior
   lines of `bone diff` and `bone patch`) need a design of their own:
   functions run as WebAssembly under fuel, called "probes" below.
5. `inspect` moves to B, and the C front end, the interpreter, the C
   tools, their unit tests and the C fuzzers are deleted (stage 6). The
   probes follow (stage 7). What stays in C is the host: the command
   line, the Wasmtime embedding, the host capabilities and the argument
   reader, about 5,000 lines.

The cost is speed: B, which has no optimizer, checks `compiler/` in about
2.9 s where C takes 0.21 s. The gain is one front end to change per feature,
a faster suite (its slowest test stops running C), and a specification without a
second set of execution rules.

## 2. Inventory of `src/`

Line counts at `26c20984`. "Object" is the size of the Release object file
(text, data and bss), to show what the binary loses.

### 2.1 The front end (goes)

| File | Lines | Object | What it does |
| --- | ---: | ---: | --- |
| `lexer.c` | 872 | 13 KB | Tokens and lexical errors; `bone_escape_read`, which the argument reader also uses |
| `parser.c` | 5,476 | 124 KB | The syntax tree and parse errors |
| `package.c` | 2,071 | 28 KB | Loading files, packages, manifests (`confine`, `deny`), path dependencies |
| `source.c` | 201 | 2 KB | Source files and line positions |
| `hir.c` | 2,224 | 30 KB | Name resolution (`BONE-RESOLVE`, `-ENTRY`, `-IDENTITY`, `-MATCH-003`) |
| `typecheck.c` | 10,842 | 167 KB | Types, patterns, failure, authority |
| `effectcheck.c` | 1,937 | 25 KB | Effect rows |
| `contract.c` | 906 | 10 KB | Contract checks and the table of obligations |
| `boundary.c` | 1,505 | 25 KB | Boundaries of `bone.package` |
| `ir.c`, `ir_writes.c` | 3,333 | 56 KB | Lowering to the typed IR, dropped values |
| `ownership.c` | 1,036 | 16 KB | Moves of capabilities |
| `ir_recursion.c` | 1,870 | 31 KB | The recursion check and its call graph |
| `ir_text.c` | 1,103 | 29 KB | The IR as text (`inspect --ir`, for `tests/compiler_ir.py`) |
| `inspection.c` | 1,124 | 35 KB | `bone inspect` JSON |
| `compilation.c` | 977 | 14 KB | The compilation session the commands share |
| `diagnostic.c`, `resource.c`, `intrinsic.c` | 281 | 4 KB | Diagnostics, resource limits, the intrinsic table |
| `formatter.c` | 910 | 10 KB | `bone fmt` |

### 2.2 The interpreter (goes)

| File | Lines | Object | What it does |
| --- | ---: | ---: | --- |
| `interpreter.c` | 5,246 | 92 KB | Runs the IR with the step, depth, value, text and host-call budgets; explains false tests |
| `interpreter_data.c` | 1,226 | 19 KB | Values, rendering, equality, hashing |
| `behavior.c` | 2,648 | 40 KB | Runs functions on test calls and generated inputs, shrinks, compares two versions |
| `contract_evidence.c` | 115 | 2 KB | The `// evidence:` lines |

### 2.3 The contract tools (ported to Bone, then go)

| File | Lines | Object | What it does |
| --- | ---: | ---: | --- |
| `declaration_index.c` | 720 | 12 KB | Declarations, identities, targets, fingerprints |
| `sha256.c` | 127 | 2 KB | SHA-256, for fingerprints |
| `contract_view.c`, `contract_vacuity.c` | 1,020 | 16 KB | `bone contracts`, `--stats`, contracts that say nothing |
| `contract_diff.c` | 1,876 | 38 KB | `bone diff` |
| `patch.c` | 1,136 | 19 KB | `bone patch` |
| `merge.c` | 2,106 | 36 KB | `bone merge`, `bone merge-file` |

### 2.4 The host (stays)

| File | Lines | Object | What it does |
| --- | ---: | ---: | --- |
| `main.c` | 2,260 | 38 KB | The command line. About half is the C compiler's commands and goes; the option parsing, `fmt`'s transactional writes, output rendering and `run`'s grants stay |
| `wasm_cli.c` | 1,449 | 20 KB | Runs B in memory (`build_in_compiler`), opens modules, serves imports, translates outcomes |
| `wasm_host.c` | 599 | 8 KB | The Wasmtime embedding: engine, fuel, stack, serialized modules |
| `host_files.c` | 1,004 | 17 KB | `ReadDirectory` and `Directory`, on disk and in memory |
| `entry_arguments.c` | 615 | 11 KB | Reads program arguments written as Bone values |
| `program_description.c` | 868 | 19 KB | Reads a module's `bone` section; builds one from the C IR (that half goes) |
| `embedded_compiler.c`, `serialize_compiler.c` | 77 | small | B and its compilation, embedded; the build tool that serializes B |
| `prelude.bone` | 798 | | The standard prelude, embedded as text and granted to B in memory |

The host borrows the interpreter's types: `BoneInterpreterResult`,
`BoneInterpreterValue` and `BoneHostValue` carry outcomes and arguments
between `entry_arguments.c`, `host_files.c` and `wasm_cli.c`, and the
argument reader calls `bone_escape_read` from the lexer. Stage 7 gives the
host a small value type of its own (Int64, Bool, `()`, Text, Bytes and
aggregates, as the argument reader produces them) and a copy of the escape
reader, about 300 lines in place of `interpreter_data.c` and `lexer.c`.

### 2.5 What each command uses today

| Command | Today | After |
| --- | --- | --- |
| `check` | C front end | B, new entry `--check` |
| `fmt` (`--check`, `--stdout`) | `formatter.c`, C parser; `main.c` writes transactionally | B's format mode (exists); the host keeps the transaction |
| `inspect` | `inspection.c` | B (`--references`, `--types`, `--effects` exist as text) |
| `inspect --ir`, `--ir-all` (hidden) | `ir_text.c`, for `tests/compiler_ir.py` | B's `--ir`, `--ir-all` (exist); the comparison goes |
| `run file.bone` | C front end, then the interpreter | B builds in memory, Wasmtime runs |
| `run --wasm` | C front end for diagnostics, then B | B alone; `--wasm` goes (question 3) |
| `run module.wasm` | Host only | Unchanged |
| `test` | C front end, then the interpreter, which explains false tests | B's module of tests, which explains them (exists) |
| `test --wasm` | C front end, then B's module of tests | B alone |
| `build` | C front end for diagnostics, then B | B alone |
| `contracts` (`--all`, `--calls`, `--stats`, `--targets`) | `contract_view.c`, `declaration_index.c` | Bone, entry `--contracts` |
| `contracts --evidence`, `--seed` | `behavior.c`, interpreter | Probes (section 4.4) |
| `show` | `declaration_index.c` | Bone, entry `--show` |
| `diff` | `contract_diff.c`; behavior lines from `behavior.c` | Bone, entry `--diff`; behavior lines from probes |
| `patch` | `patch.c`, formatter, front end; behavior from `behavior.c` | Bone computes the patched files and the report; the host writes them transactionally |
| `merge`, `merge-file` | `merge.c` | Bone computes the merged files; the host writes them |
| `--version` | `main.c` | Unchanged |

## 3. The contract tools and the formatter

The formatter is already in Bone: `compiler/format.bone` prints exactly what
`bone fmt` prints on all 989 corpus files and their 1,978 altered copies
(`compiler_front_end`). Moving `fmt` costs only the host glue.

The contract tools could stay in C only on top of a front end, and the C
one goes. There are three ways to keep them:

1. **Port them to Bone, as entry points of B.** B already has the tree, the
   resolver, the types and the formatter; the tools add the declaration
   index, the views, the text comparison of clauses, patch splicing and
   merging, all of which is text and list work Bone does well. SHA-256 for
   fingerprints is about 150 lines of Bone with the prelude's `bit_and`,
   `bit_xor` and shifts. The front end took about 0.63 Bone lines per C line
   (about 20,600 lines of `compiler/` outside the back end, against about
   32,500 of C), so the tools' 6,985 lines of C (2.3) are about 4,500 to
   5,000 lines of Bone, plus the probes (4.4). Writing files stays in the host: B returns the new contents
   of each file and the host writes them all or none, as `fmt` does today.
2. **Keep them in C, fed by B.** B would print its declaration index and
   checked tables in a serialized form, and the C tools would read it. This
   needs an interchange format designed only to be thrown away, and keeps
   C that section 10, item 5 says goes.
3. **A separate Bone package for the tools,** embedded as a second module.
   It would include the whole front end through a path dependency, so the
   binary would hold the front end twice and the build would bootstrap two
   modules.

Recommended: the first. Each tool is an entry mode of `compiler/main.bone`,
like `--build`, so `bone` embeds one module. Rough sizes, in Bone lines:

| Tool | C lines | Bone, estimated | Notes |
| --- | ---: | ---: | --- |
| Declaration index, fingerprints, SHA-256 | 850 | 700 | Shared by all tools |
| `contracts`, `show` | 1,020 | 800 | Boundary lines first (internal authority 6.5) |
| `diff` without behavior | 1,880 | 1,400 | Manifest comparison and `holds` facets included |
| `patch` without behavior | 1,140 | 800 | Splices by declaration span, formats, checks |
| `merge`, `merge-file` | 2,110 | 1,500 | `merge-file` is git's driver; the host writes its result |
| Behavior runs (probes) | 2,760 | design first | Section 4.4 |

## 4. The interpreter's roles and what replaces each

### 4.1 `bone run` and `bone test` without `--wasm`

Replaced by the module B builds, as `--wasm` does today. The explanation of
a false test already comes from the module of tests (bone-wasm-backend.md,
section 8). The runs differ in what the interpreter alone does:

- **Start-up.** The interpreter starts at once after the check; a module is
  built first. `bone run tests/programs/text_to_int` takes 7 ms in the
  interpreter and 42 ms with `--wasm`; `bone test` of a 250-test file
  (`validated-tests` of the stress workloads) 9 ms against 106 ms; `bone
  test compiler` 0.24 s against 3.1 s, nearly all of it building the
  compiler's module of tests.
- **Budgets.** The value, text and host-call budgets have no WebAssembly
  counterpart beyond the memory limit and go, with the paragraph of the
  specification that charges the data layer against them (4.2).
- **Interpreter-only code paths:** `local_use` and its validator (ROADMAP,
  Known gaps), the interpreter's thread and its 64 KiB of stack per call
  level, and `programs_interpreter`.

### 4.2 Step limits

`--max-steps=N` in the interpreter counts steps by the rules of
`@reference-interpreter`; in WebAssembly it grants `16 × N` units of
Wasmtime fuel (`FUEL_PER_STEP` in `src/wasm_cli.c`), and running out is
reported at the entry point, since the engine does not say where it stopped.
Four corpus runs are `interpreter_only` because the two disagree on where the
limit is met (`limit_steps`, `cli_long_loop`, `for_diverge_and_step_limit`,
`prelude_runtime_error_location`), and `tests/run_cli` checks the location
`8:18` of the interpreter's.

The limit has three uses: stopping a runaway program (the default is 10^10
steps), discarding a generated input on which a function does not finish
(`bone diff` gives a call 100,000 steps, `@diff-inputs`), and the four corpus
runs. Fuel serves the first two: it is deterministic for one `bone` binary,
which is what a repeatable report needs. Options:

1. Keep `--max-steps=N` and define a step as one unit of the engine's fuel,
   about one WebAssembly instruction, with no hidden factor; the defaults
   become fuel (1.6 × 10^11 for `run` and `test`, 1,600,000 for a call of
   `bone diff`), and the limit is reported at the entry point or the test,
   as the memory limit is. The count changes when the code B emits changes,
   and the specification says so.
2. The same with the option renamed `--max-fuel`.
3. Drop the step limit; keep `--max-depth` and `--max-memory`. A runaway
   `bone run` then runs until it is killed, and the probes still need a
   budget of their own.

Recommended: the first (question 2). The four corpus runs are recorded
again with the entry point as the location.

### 4.3 The corpus comparison of the interpreter with WebAssembly

`programs_wasm` checks every run against the interpreter and against the
expected outputs. After the deletion only the expected outputs remain. That
is the decision of 2026-12-15 ("after the bootstrap the specification and the
corpus's expected outputs are the reference"); section 6 proposes what
replaces the second implementation as a check.

### 4.4 Running functions: `--evidence`, `bone diff`, `bone patch`

`behavior.c` runs the functions of a package in the interpreter: it records
the calls the tests make, builds values from the types (boundary values
first, those a refinement states, then random ones from the function's
identity and the seed), sometimes by calling the program's own functions,
carries a value from the old program to the new, gives each call 100,000
steps, shrinks a failing input, and compares outcomes, `inout` arguments
included. Every part of it reads interpreter values.

A WebAssembly replacement needs a mode of B that builds a **probe module**:
an export per function it can run, taking its arguments through
`bone:argument` as entry points do, and returning its outcome rendered with
the `bone:render:<type>` helpers; a way to record the calls tests make (a
hook in the module of tests); and a driver in the host that gives each call
its fuel, as an entry call that resets the heap. Values cross from the old
program to the new as Bone literal text, which the argument reader already
reads, since that is the form diagnostics show. Where the generator and
the shrinker live (in the host over the program description, or in Bone,
as source B writes per type and compiles with the package) is the main
choice, and deserves a design document of its own before it is built.

Until it exists the tools can only say what the specification already
allows them to say when nothing is run: `bone diff` prints `behavior:
unknown (not analyzed)`, `bone patch` rejects nothing for a contract, and
`--evidence` has nothing to show. Question 1 is whether the C code waits for
the probes.

### 4.5 Other uses

- **Test fixtures that run the interpreter for speed:** `compiler_tests` and
  `lexer_example_tests` (`bone test` of a package), `json_example` (a 16th of
  the document) and `lexer_example` (one file). They run the module instead.
- **Stress workloads** (`tests/stress/run_stress.py`, the weekly
  `stress.yml`): `check` and `test` of 1,000 generic functions, 250 tests and
  a 128-file package, with 30 s ceilings. On B, checking the 1,000-function
  file takes about 0.27 s against 14 ms; well inside the ceilings.
- **Embedding through the compiler's C interface** (`@host`: "through the
  compiler's C interface, or by a WebAssembly host") goes; a program that
  needs other capabilities is hosted by a WebAssembly host.
- **Hand-run benchmarks** that time the interpreter against WebAssembly
  (`tests/stress/json`, `examples/json/README.md`) lose their first column.

### 4.6 Specification text that describes the interpreter

Every place below changes; the text is proposed in the stage that removes
the behavior, for the owner's approval as usual.

- The design principles, "One target" (line 177), and the meaning of
  "Implemented" (line 187): "the reference interpreter executes it, and the
  WebAssembly backend compiles it with the same observable behavior".
- Recursive types (line 689): "the interpreter bounds their depth no
  further".
- In-place update and its costs (lines 1109, 1111), and
  `@runtime-representation` (lines 3370 to 3372), which describes the
  interpreter's blocks as the reference and WebAssembly as using the same
  rule: one description remains.
- "Matching counts toward the interpreter's step limit" (line 1219), lambda
  execution "in the interpreter this counts one value and one step" (line
  1527), contracts checked "in the interpreter and in WebAssembly" (line
  1900).
- `@tests` (line 2214): "The interpreter finds that conjunct as it evaluates
  the test; with `--wasm`, the module of tests does".
- Intrinsics (line 2395): "implements once in the interpreter and once in
  WebAssembly".
- `@reference-interpreter` (lines 3215 to 3223): the section that makes the
  interpreter the definition of every program, its budgets, the memory limit
  measured on the budgets, and the paragraph charging the data layer. It
  becomes a section on execution limits: call depth, memory, steps (4.2).
- `@host` (lines 3276, 3281, 3315): the C interface, `[--wasm]` in the
  synopsis, the interpreter's text budget for host operations.
- `@wasm` (lines 3351 to 3362): "correct when `bone run --wasm` produces the
  same … as `bone run`", "the reader the interpreter uses", "exactly where
  the interpreter checks them", and the whole *Differences* bullet; the
  exception for map keys nested in their own type moves to `@data-gaps`.
- The commands table and the status table (lines 3389, 3399), and
  `@diff-inputs` (line 3604): "A call may take 100,000 steps".

Outside the specification: `README.md`, `AGENTS.md` (priority 2 and the
tests section), `ROADMAP.md` (Known gaps: step limits, `local_use`),
`tests/README.md`, `docs/feature-status.md` (which compares the two back
ends and mostly goes), `docs/wasm-backend.md`, `docs/data-layer.md` and
`compiler/README.md`.

## 5. Order of work

Each stage leaves the fast suite green in the one build that remains. Sizes
are rough.

**Stage 0: Wasmtime in every build.** Small, low risk. `BONE_ENABLE_WASM_BACKEND`
goes and a missing `BONE_WASMTIME_ROOT` is a configure error
(`wasm_backend_config_rejections` stays). CI: `test` and `wasm-linux` become
one Linux job, `macos` and `wasm-macos` one macOS job; `sanitize` and
`stress.yml` fetch Wasmtime too. Measured: a sanitized Wasm build
(`-DBONE_ENABLE_SANITIZERS=ON`, RelWithDebInfo, macOS) bootstraps, and
`bootstrap_fixed_point`, `bootstrap_seed`, `run_cli`, `run_module_cli`,
`test_cli`, `json_example` and `programs_wasm` pass under ASan and UBSan (2
min 15 s with 8 jobs, `programs_wasm` 121 s); Linux is not tried yet.
`programs_interpreter` and the `slow` labels of the non-Wasm build go.

**Stage 1: write down what C knows.** Medium, low risk, mostly mechanical.

- The C unit tests (`tests/*_tests.c`, about 20,800 lines, about 400 test
  functions) compile source strings and assert diagnostics, runtime results
  or internal structures. The first two kinds become corpus cases whose
  expected outputs C records (a program that does not check reports its
  diagnostics on `bone run`; a new `"command": "check"` run kind makes it
  explicit). Assertions on the IR, sessions and internal tables are dropped
  (AGENTS.md: assert what a user could observe).
- The altered copies that `compiler_front_end` and `compiler_checks` make
  (dropped and cut lines, a removed `use`, `Int64` written `Bool` and the
  rest) are kept as generators, and C's verdicts on the corpus and on them
  are recorded as expected outputs: one file per tree, the diagnostics in
  order, and for each file `bone fmt` accepts, that it does. The size is
  measured first; if it is more than a few megabytes, a fixed sample of the
  altered copies is recorded instead.
- B is run on all of it while C is still there; every disagreement is a bug
  in B, fixed in this stage.
- From the end of this stage `compiler_front_end` and `compiler_checks`
  compare B with the recorded verdicts instead of running C, so that moving
  `check` and `fmt` to B does not leave them comparing B with itself. Their
  comparisons of each expression's type and each reference with `bone
  inspect` (162,185 expressions and 16,909 locals) end here: they checked
  the port, not something a user observes, and recording them would pin
  output of the size of `bone inspect compiler` (54 MB).

**Stage 2: `check`, `build`, `run --wasm` and `test --wasm` on B.** Medium,
medium risk.

- `compiler/main.bone` gains `--check`, which loads, resolves and checks each
  path and prints its diagnostics in both forms `bone check` prints
  (human and `bone.diagnostic/1` JSON), with spans in lines and columns.
  The host renders nothing of its own but load and usage errors.
- `build`, `run --wasm` and `test --wasm` stop running the C front end
  first: B reports the diagnostics of `--build` itself.
- To match today's behavior: the messages of load errors, which
  `compiler_checks` never compared; dependencies given as absolute paths or
  outside the root granted as `source` (the host grants `/` with a prefix);
  and the limits of 256 nested expressions, which B reports only for
  lambdas more than 64 deep, while `@data-gaps` states `BONE-RESOLVE-004` for
  a chain of about 250 terms. The 256-diagnostic limit of
  `cli_diagnostic_limit` is not in the specification (question 6).
- The comparisons run on the verdicts recorded in stage 1, so they still
  hold B to what C said.

**Stage 3: `fmt` on B.** Small, low risk. The host sends each file to B's
format mode and keeps `bone_format_write_transaction`; `formatter_cli` and
the `formatter_canonical_*` tests pass unchanged.

**Stage 4: `run` and `test` on WebAssembly only.** Medium, medium risk
(specification text). The interpreter is no longer reachable from the
command line. `--wasm` goes (question 3), the step limit takes its new
meaning (question 2), `tests/programs/run.py` loses the interpreter mode,
`interpreter_only`, `wasm_max_depth` and `wasm_max_memory`, the four
step-limit runs are recorded again, and `compiler_tests`,
`lexer_example_tests`, `json_example` and `lexer_example` run modules only.
The specification changes of 4.6 that concern execution land here.

**Stage 5: the contract tools in Bone, without running functions.** Large,
medium risk. In this order, each switched over when its CLI tests pass on B:
the declaration index, fingerprints and SHA-256; `contracts` and `show`;
`diff --no-behavior`; `patch --no-behavior`; `merge` and `merge-file`. The
CLI tests (`contracts_cli`, `diff_cli`, `patch_cli`, `merge_cli`,
`merge_git`, `cli_boundaries`) are the oracle. While C is there, `diff`,
`patch` and `contracts --evidence` with runs stay on C and only the
commands without runs go to B; the tests that need runs are split from the
rest, and at the deletion they wait for stage 7 (question 1).

**Stage 6: `inspect` on B, and the deletion.** Medium, low risk if the
stages before hold. `inspect` prints B's view (question 5). Deleted: the
files of 2.1, 2.2 and 2.3, the C half of `program_description.c`, their
headers in `include/bone/`, the C unit tests, `tests/lexer_counts.c`, the
comparison scripts' C parts (`compiler_ir.py` and the C half of
`lexer_example.py`; `compiler_front_end.py` and `compiler_checks.py` keep
only the generators and the recorded verdicts), and
`fuzz/parser_fuzzer.c` and `fuzz/package_fuzzer.c`. The host gets its value
type and escape reader (2.4). The checks of section 6 replace what goes.
About 53,000 lines of C, 4,800 lines of headers and 21,000 lines of C
tests leave the repository.

**Stage 7: probes.** Large, high risk; designed first (4.4). Brings back
`--evidence` and the behavior lines of `diff` and `patch`, and enables the
differential check of 6.4.

If question 1 is answered "wait", stage 7 comes before stage 6 and the C
code stays until it is done.

**CI after stage 6.** Three jobs: Linux and macOS, each building with
Wasmtime and running the bootstrap checks then the fast suite; `sanitize`,
the same on Linux with ASan and UBSan, which now covers only the host but
the host is where the remaining C is; `fuzz-smoke`, with the fuzzer of 6.5.
`stress.yml` stays, on B.

## 6. Testing after: what keeps one implementation honest

### 6.1 What there is

- **Expected outputs.** 551 corpus cases, the CLI tests, and after stage 1
  the harvested C tests and verdicts. They are the reference (decided
  2026-12-15). Their weakness is that `run.py --update` records whatever the
  one implementation does, so a wrong output reviewed carelessly becomes the
  reference; with two implementations a disagreement stopped that.
- **Independent oracles.** `json_example` against Python's `json` module;
  the planned tools (`grep`, `wc`, `sort` and the rest, ROADMAP step 4)
  against the system's; `programs_js_host`, a second host for the same
  modules. These are the only checks not derived from Bone itself.
- **The fixed point** (B builds C, B = C) and **the seed** (A = seed when
  the digest matches). They show that the compiler compiles itself
  consistently and reproducibly. A miscompile that changes the compiler's
  own behavior usually breaks the fixed point; one in a construct the
  compiler does not use, or that changes what it does consistently, does not.
- **Run-time contracts** in every run of every program, the compiler
  included, and `bone test compiler`.

### 6.2 Differential check against the seed

The seed is an older build of the same compiler, built from older sources.
Building every corpus program with the seed as well as with B, and running
both, compares two compilers that differ by every change since the last seed
update. The seed already runs every mode B has (`--build`, `--ownership`),
so this needs no new compiler code:

- **Runs:** each corpus case built by the seed and by B, every run compared
  with the other and with the expected output.
- **Diagnostics:** the seed's and B's `--check` (from the next seed update
  on; `--ownership` before) on the corpus and its altered copies.

A case may differ on purpose: a semantic change the specification records,
or a case using a feature the seed rejects. Those are named in
`tests/seed-differs.txt`, emptied by `scripts/update-seed.sh`, as
`wasm-unsupported.txt` once listed what the back end could not yet build.
Cost: one more build of the corpus by a compiler run from its `.wasm`, in
batches of 250 paths a run; about the time of `programs_wasm`'s builds.

### 6.3 Harvested oracles

Stage 1 turns the C front end's verdicts into expected outputs before it
goes. They age as the language changes, and each change to one is reviewed
like any other expected output.

### 6.4 Generated inputs, two compilers

Once probes exist (stage 7), the comparison `bone diff` makes between two
versions of a package can be made between two compilers on one package:
every function of every corpus package run on the same generated inputs in
the module the seed builds and in the one B builds. That reaches inputs no
expected output names. It runs in CI, not in the fast suite.

### 6.5 Fuzzing the compiler

The two libFuzzer targets fuzz the C parser and loader. They are replaced by
one target that runs B (through the host, as `bone check` does) on each
input as a file of a package, and fails when B traps, reports an internal
error, or runs out of a fixed fuel budget, rather than reporting
diagnostics or succeeding. A run starts an instance of B from its
serialized compilation (a `bone build` of a small file takes 38 ms in all),
so `fuzz-smoke`'s 1,000 runs take tens of seconds.

### 6.6 The specification's listings

The specification holds listings with stated outputs ("prints `6700`").
Making each one a corpus case, as `e6_conformance` does for one program,
ties the expected outputs to the rulebook rather than to the
implementation. Medium cost; worth doing once, then for each new listing.

### 6.7 Recommendation

Keep 6.1, do 6.2 and 6.3 before the deletion, 6.5 with it, 6.6 after it, and
6.4 with the probes. The seed differential is the cheapest replacement for
the interpreter as a second opinion, and with the harvested verdicts it
covers both halves of what C checked: what programs do and what the checker
says about them.

## 7. Costs

### 7.1 Time

Measured at `26c20984`, Release, median of five. "B" is B run from
`build-release/bootstrap/b.wasm` through `bone run`, which compiles B with
Cranelift first (0.39 s, an empty run); the embedded `bone` loads Wasmtime's
serialized compilation instead, so the B column subtracts it.

| Work | C | B | Ratio |
| --- | ---: | ---: | ---: |
| `check` of `tests/programs/text_to_int` (one small file) | 7 ms | about 30 ms | 4× |
| `check` of `examples/json` | 10 ms | about 70 ms | 7× |
| `check` of the 128-file stress package | 10 ms | about 40 ms | 4× |
| `check` of the 1,000-function stress file | 14 ms | about 0.27 s | 19× |
| `check` of `compiler/` (`--ownership`) | 0.21 s | about 2.96 s | 14× |
| `fmt --check` of `compiler/` (B formats its 50 files) | 0.14 s | about 1.1 s | 8× |
| `run` of `text_to_int` | 7 ms | 42 ms | 6× |
| `test` of 250 tests (stress file) | 9 ms | 106 ms | 12× |
| `test compiler` | 0.24 s | 3.1 s | 13× |
| `build compiler` (C check and B) | | 3.6 s | |

The small-file B figures come from `bone build`, which runs the embedded B
(38 ms for `text_to_int`, 81 ms for `examples/json`, both including C's
check); the large ones from the runs above. Of B's 2.96 s on `compiler/`,
loading and resolution take about 0.5 s, and with the types about 2.1 s.
Peak memory for `compiler/`: 113 MB in C, 287 MB in B as measured (B
compiled from `.wasm`), 248 MB for `bone build compiler` from the embedded
B.

So for small files B adds tens of milliseconds, mostly starting the
instance; for large packages it is about 14 times slower. The optimizer
(deferred until the language is feature complete) made the front end 1.5 to
3 times faster when Binaryen's `-O` was measured (bone-wasm-backend.md,
section 6).

### 7.2 The fast suite

Measured with `ctest -LE slow -j 8` on the Release Wasm build: 3 min 50 s
in all. `compiler_checks` alone takes 165 s, `programs_wasm` 27 s,
`lexer_example` 14 s and `compiler_front_end` 11 s. After stage 6
`compiler_checks` and `compiler_front_end` run B against recorded verdicts,
with no C runs and no comparison of every expression's type through `bone
inspect`; `programs_wasm` stops running every case in the interpreter; and
`lexer_example` stops comparing with the C lexer. The seed differential
(6.2) and the harvested cases add back something like the corpus builds.
The suite should end well under half its time, though `bone test` of a
large package gets slower (7.1). This is an estimate, to be measured at
stage 6.

### 7.3 Size

`bone` (Release) is 9.7 MB: B 2.8 MB, its compilation 5.8 MB, and about
1.0 MB of C, of which the files that go are about 0.9 MB of object code.
Wasmtime is a dynamic library of 29 MB, needed already. The tools ported to
Bone make B larger: at the ratio of today's B, about 5,000 more lines add
roughly 0.6 MB to B and 1.2 MB to its compilation. So `bone` stays about
the size it is, between 9.5 and 11 MB. The fixed point and the bootstrap
take longer in proportion to B (A and B each take about 5 s in a Debug
build now).

### 7.4 What is lost

- **A second implementation.** The interpreter was written independently
  of the back end and caught disagreements no expected output named.
  Section 6 is the replacement, and it is weaker.
- **Speed of the check** on large packages (7.1), until there is an
  optimizer.
- **Step-limit locations** and a step count defined by the language rather
  than by the engine (4.2).
- **Building without Wasmtime.** Every build needs Wasmtime's C API
  archive (`scripts/fetch-wasm-deps.sh`), so `bone` builds only where
  Wasmtime does; there is no fallback.
- **The C debugger and sanitizers on the compiler.** A fault in B is a
  runtime error with its Bone location, which is often enough. A bug in
  the runtime routines B emits (the allocator, counts) corrupts only the
  module's own memory and shows as a wrong result or a trap, which no
  sanitizer sees.
- **Embedding through the C compiler interface** (`@host`).
- **`--evidence` and behavior lines** for as long as the probes take, if
  question 1 is answered "do not wait".

## 8. Open questions (decided on 2026-12-20: every recommendation accepted)

1. **Does the deletion wait for the probes?** Recommended: no. Stage 6
   deletes C once `contracts`, `show`, `diff`, `patch` and `merge` work
   without runs, and the specification marks `--evidence` and the behavior
   lines of `diff` and `patch` "Not supported" until stage 7. Waiting keeps
   about 53,000 lines of C, every language change twice, and the 165 s
   `compiler_checks` for the length of the probe design and its build. The
   tools' reports stay honest in between, since the specification already
   defines what they print when nothing is run.
2. **What is a step?** Recommended: keep `--max-steps=N`, a step is one
   unit of Wasmtime fuel with no hidden factor, the default and the 100,000
   steps of `@diff-inputs` scaled by 16 so that the same programs finish,
   and the limit reported at the entry point or the test. The alternatives
   are a rename to `--max-fuel` or dropping the limit (4.2).
3. **What happens to `--wasm`?** Recommended: it is removed, and passing it
   is a usage error like any unknown option, since nothing else runs a
   program. Accepting it silently would keep an option that means nothing.
4. **Is the language frozen until the deletion?** Until stage 6 every new
   feature goes into both front ends, as section 10, item 6 says.
   Recommended: no new language features from stage 1 to stage 6, only
   fixes, so that nothing is built twice; internal authority, stage 2 on
   (minting in the declaring module), starts after the deletion.
5. **What does `bone inspect` print?** `@inspection` says JSON of the
   syntax, resolved names, types, effects and contract obligations, shaped
   by the compiler. B knows the references, types, rows and IR that it
   prints as text for the comparisons today; it has no table of contract
   obligations, which is a C structure. Recommended: `inspect` prints B's
   names, types and rows as JSON, `--ir` stays hidden, obligations are
   dropped, and `@inspection` lists what it holds.
6. **What of limits the specification does not state?** C stops at 256
   diagnostics and at 256 nested expressions in several passes; B reports
   the nesting limit only for lambdas nested 64 deep and has no diagnostic
   limit. The specification states `BONE-RESOLVE-004` for a chain of about
   250 terms, but no diagnostic limit. Recommended: B implements the nesting
   limit the specification states, since a deeper expression could otherwise
   exhaust B's stack, and the diagnostic limit goes with
   `cli_diagnostic_limit`.
7. **Where does the argument reader live?** Recommended: in the host for
   now, with a host value type and a copy of the escape reader (2.4). Moving
   it into the module, as readers B generates per type like the renderers,
   is the Bone rewrite of section 10, item 5, and can come later.
8. **The seed differential with a list of intended differences** (6.2).
   Recommended: yes, emptied at every seed update. Without the list every
   intended change would force a seed update.
9. **Where does the prelude live?** After stage 6 `src/` is the host;
   `src/prelude.bone` is part of the language. Recommended: move it to
   `prelude/prelude.bone` at the next seed update, since the seed's digest
   names files by path and the move changes it.
