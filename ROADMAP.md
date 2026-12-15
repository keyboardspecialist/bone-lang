# Bone plan

This is the one plan for the project. It says what v0.1 is, the order of work,
and the decisions already taken. Update it in the same change that completes or
re-scopes a step; do not keep status anywhere else.

## What Bone is for

Bone is a language for contract-based programs. A declaration's
contract — its types, effects, capabilities, `requires`, `ensures` and refinement
predicates — should say what the code means compactly enough that an agent or a
reviewer can work from the contract instead of reading the implementation. That
uses far less of an agent's context window than source text, and it makes the
consequences of a change reviewable as a contract delta rather than a diff.
[docs/ai-native-workflow-notes.pdf](docs/ai-native-workflow-notes.pdf) describes
the workflow this is aiming at.

Put the other way around: the code is a semantic product of its contract, and
the aim is to shrink the surface a change has to be reviewed on. Nobody should
need to read ten thousand lines if they know how the contract changed, how it
is enforced, and that the code honors it. A tool earns its place by answering
one of those three questions; showing or comparing code is the fallback for
what the contracts do not yet say.

For that to work, three things have to be true, and they are how every step
below should be judged:

1. **Contracts are compact.** Tooling can show the contract surface of a
   package in a fraction of the size of its source.
2. **Contracts are trustworthy.** Each one carries an honest evidence status
   (declared, runtime-checked, tested, proved, unknown), and unchecked claims
   are not presented as checked.
3. **Contracts are strong enough to carry meaning.** The language can express
   real postconditions over real data, not only sign checks on integers.

## Goal: v0.1

Every program the interpreter runs also compiles to WebAssembly and behaves
identically, the language has enough of a data layer to write small real
programs, and the contract surface of a program can be extracted, trusted and
compared.

v0.1 is done when:

- `bone build <package> -o out.wasm` and `bone run --wasm` work for the whole
  language the interpreter supports, including console output, arguments and
  configuration;
- the programs in `examples/` and the E6 conformance program produce the same
  output under both back ends;
- text can be built and inspected (concatenation, length, integer formatting
  and parsing), and there are list and map types with iteration;
- `bone contracts` prints a package's contract surface, and it is measurably
  smaller than the source;
- every contract clause that is accepted is also checked at run time, in both
  back ends, or is reported as unchecked;
- the fast test suite passes in the default and the Wasm-enabled build, locally
  and in CI.

## Steps

| # | Step | Status |
| --- | --- | --- |
| 1 | Reset the repository | done |
| 2 | Simplify tests and build | done |
| 3 | Fix front-end bugs and friction | done |
| 4 | Wasm backend from the typed IR | done |
| 5 | Retire the old pipeline | done |
| 6 | Turn on the Binaryen optimizer | done |
| 7 | Data layer | done |
| 11 | Apply the specification review to the compiler | done |
| 8 | Remaining language friction | design items done; smaller issues open |
| 9 | Packaging | done |
| 10 | Workspace cleanup, rename to Bone, merge to `master` | done (2026-12-14) |

The contract track runs alongside the steps above; it touches the front end and
tooling, not the back end.

| # | Contract track | Status |
| --- | --- | --- |
| C1 | Compact contract view: `bone contracts` | done |
| C2 | Trustworthy contracts | done: loop clauses and recursion measures checked, evidence view with boundary values, shrinking and seeds, empty contracts reported |
| C3 | Contract delta between two versions | done; the report is smaller than the text diff for the median change |
| C4 | Stronger contracts over data | done (with step 7) |
| C5 | Measure the thesis | two experiments run, both inconclusive; review saved no context |
| C6 | Semantic patches | first version done; patches that break a contract are rejected |
| C7 | Declaration-level merge | first version done |

### After v0.1: the order (agreed 2026-12-14)

v0.1 is merged. What comes next is decided by the thesis: whether a reviewer
or agent working from contracts does better than one reading the code. Both
experiments so far were inconclusive, largely because the `bone diff` report
is larger than the text diff it describes.

1. Done: C3, make the report smaller than the diff it describes (median
   0.96 of the diff over the 38 recorded changes, 0.77 over the second
   experiment's twenty; see C3).
2. Done: performance that larger packages hit. The interpreter shares values
   on read instead of copying them, so loop-built chains are linear; compile
   time is about linear in the number of functions (see step 8), including
   `bone contracts`; a full `bone diff` of a 3,500-line package takes a few
   seconds (it took 20 to 46), and all 38 recorded experiment changes run in
   27 s with eight jobs; failures are located by binary search over a line
   table.
3. C1: one declaration together with what it depends on. Done:
   `bone contracts <package> <target>…` and `--calls`.
4. C5: a third experiment, with changes a careful diff reader gets wrong
   and an arm that has both the source and the report. In progress: the
   protocol, the packages brought up to date and the harness are in
   [experiments/contract-review-3](experiments/contract-review-3/README.md);
   the changes are written next, then the 240 runs.
5. Proposed, needs the owner's decision: a declaration store, so that many
   agents work on one Bone package at once without a worktree each.
   Branches are overlays of declarations over a trunk snapshot, a commit is
   a checked `bone patch`, landing is `bone merge` with the behavior check,
   and files are an export; git keeps the history. Storage is open (the
   note proposes SQLite; not settled). Early proposal, design only, in [docs/declaration-store.md](docs/declaration-store.md).
   To discuss with the owner: how many agents can work on the same source
   file without worktrees or git. Evidence so far (2026-12-15): parallel
   agents in worktrees conflicted at merge in `compiler/format.bone` and
   `examples/json/*.bone` while touching different declarations, and two
   agents editing `compiler/` at once had to be told which files to stay
   out of. The store would remove the Bone-file conflicts; the spec,
   README and ROADMAP conflicts are outside it, as the note says.
6. Proposed, needs the owner's decision: static call-site and bounds
   checks, then C6. Within a package, show at compile time that each call
   meets the callee's `requires` and refined parameter types, and that
   arithmetic over known ranges cannot overflow or leave a refined type;
   report a refuted obligation with a concrete input, and say for a broken
   contract whether any caller in the package can produce the input. No
   SMT: intervals over `Int64`, variant sets and callee contracts as
   summaries; run-time checks stay. Then C6, an authoring experiment on the
   C5 intents with and without these checks. Design only, in
   [docs/static-checks.md](docs/static-checks.md).
7. Tool parity: `bone merge` runs the behavior check; `--evidence` and
   `bone diff` run implementation methods.
8. Done: tuple unpacking, requested by the owner: destructuring `let`,
   `let … else`, patterns in `for` and quantifier headers, alternatives
   `p | q` and `Int64` range patterns (decided 2026-12-14).
9. On demand: `fails<E>` on host operations, very deep values in Wasm,
   entry arguments nested past 64 levels, generic refined entry arguments.
10. After v0.1, a later language version (owner, 2026-12-15): capabilities
   as authority within the program, not only from the host. Program-defined
   capabilities that only their module can create, that carry data (refined
   authority, such as a refund limit for one account), are attenuated as
   they are passed down, and are flagged by `bone diff` when they spread.
   Takes in callbacks that use capabilities (next item). The owner considers
   it a major direction; it is designed after self-hosting.
11. After v0.1, by design and with the owner: callbacks and lambdas that use
    capabilities.

### Self-hosting and real tools (owner's decision, 2026-12-14)

Real programs pull the language forward: many items in the specification's
"Later" table wait on "a real program that needs it". The largest one is
Bone's own compiler.

1. Language and host features, each designed first (`docs/design/`), its
   exact rules approved by the owner and recorded in the specification, then
   implemented in both back ends with programs in `tests/programs`:
   - a `Directory` capability scoped to roots given with `--dir`, standard
     error output, the process exit status, and `fails<E>` raised by the host;
   - done: a `Directory` capability, standard error, the exit status and
     host-raised failures (the item above);
   - done: `Bytes`, and Text slicing, searching and splitting;
   - done: tuple unpacking in `let` and `for`, and or-patterns;
   - done: lambdas, anonymous functions that capture values when created,
     and the prelude's `map`, `filter`, `fold` and `sort_by`;
   - done: memory reclamation in WebAssembly within one entry call;
   - in progress: character literals, `\u{…}` escapes, C++-style raw text
     `R"(…)"` and `..=` (`docs/design/literals-and-escapes.md`); binding
     `is`, bit operations, bare `return` and small helpers
     (`docs/design/control-and-operators.md`);
   - later, owner's decision 2026-12-15: Swift's rule for `try`, so that one
     `try` covers every call in its operand that can fail (today it covers
     the outermost operation only, so `try f(try g(x))` needs two).
2. Real tools written in Bone, each a test of robustness and speed in both
   back ends, with timings recorded: a Bone lexer, a JSON reader and
   formatter, and the like. On the docket (owner, 2026-12-15): the classic
   command-line tools other new languages are proving themselves with,
   such as `grep`, `awk`, `wc`, `sed`, `sort`, `uniq`, `cut`, `head`/`tail`,
   each compared with the system tool on the same inputs and timed.
   Self-hosting comes first; these fill in around it.
3. The front end in Bone: lexer, parser and checks, compared with the C
   compiler on every program of the corpus (tokens, trees, diagnostics).
   Started: `compiler/` holds the lexer and the parser. On every file of the
   corpus and the examples, and on altered copies, its tree printed back as
   source is what `bone fmt` prints, and its first error is the C
   compiler's (`tests/compiler_front_end.py`). The checks are next.
4. A back end in Bone that writes WebAssembly binaries directly, without
   Binaryen. Bootstrap: the C compiler builds the Bone compiler to Wasm,
   which rebuilds itself until the output stops changing.

### Approved cleanups (2026-12-14), all done

Agreed with the owner after an audit of rules left by earlier work. Each is
one commit and is recorded in the specification when it lands.

1. Contracts on methods: every declaration with a body takes `requires`,
   `ensures`, `fails` and `decreases`. A trait method's clauses bind every
   implementation and are checked at whichever implementation a call
   reaches; an implementation may add `ensures`, `fails` lines and
   `decreases`, not `requires`. Implementation methods first, trait
   contracts second; running methods in `--evidence` and `bone diff` later.
   Done: implementation methods and capability operations with a body take
   all four clauses, and trait method clauses bind every implementation; an
   implementation method may not declare `requires`. Still to do: a trait
   clause cannot pass a `Self` value to a generic function.
2. Host capabilities (`Console`, `Configuration`) declared once in the
   prelude, so the host no longer recognizes a program's own declaration
   by name. Done.
3. Panic and failure messages printed whole (no 191-byte cut). Done.
4. The specification's separators enforced: a newline between statements,
   a newline or comma between `match` and `recover` arms. Done.
5. One overflow message, including negating the smallest `Int64`. Done.
6. The 12 remaining `legacy_*` programs renamed and tidied. Done.
7. `bone patch` reports the behavior check of `bone diff` (C6). Done, and
   it rejects a patch that newly breaks a contract unless given
   `--accept-broken` (owner's decision). `bone merge` does not run the check
   yet.
8. The test suite's cost: measure compiling against running; `bone run` of a
   built module; build each corpus program once per Wasm mode; Wasmtime's
   compilation cache; corpus tests that count their workers against
   `ctest -j`. Done: Binaryen is loaded only to emit Wasm (startup 146 ms
   to 5 ms), `bone run` runs a built module, the corpus builds each program
   once; the Wasm builds' suites went from about 130 s to 28 s. The cache
   was not needed.
9. An error value nested more than 256 levels deep: the interpreter refuses
   to build it, Wasm builds and prints it. Make the back ends agree. Done in
   the interpreter (every walk over a value is iterative; 100,000 levels
   work). Still to do:
   - Wasm's generated equality and failure rendering call once per level,
     so a value some 200,000 levels deep exhausts its stack.
   - An entry argument may be nested at most 64 levels.

### 1. Reset the repository — done

Work happens on `v0.1-dev`, branched from `master`. The handoff notes, status
snapshots, execution ledger and historical PDFs are gone; `AGENTS.md`, the
README and this plan replace them. The GitHub remote is configured as `origin`.

### 2. Simplify tests and build — done

- The Python test supervisor, its self-tests and the audit runner are gone;
  tests are plain CTest tests with timeouts.
- Tests are labeled `unit`, `cli`, `wasm`, and `slow` for anything over
  about 10 s. `ctest -LE slow` is the everyday command.
- CI runs default and sanitizer jobs on Linux, and a default job and a Wasm
  job on macOS; the Wasm job runs every test in the Wasm build, `slow`
  included. The workflows have not run on GitHub yet.

Left over:

- A Linux Wasm CI job. The Linux Binaryen release ships only a static C++
  library, which the C-only link cannot use yet.
- A Wasm-enabled `bone` spends about 0.13 s per launch loading Binaryen and
  Wasmtime, even for commands that do not use them. Load them on demand.

### 3. Fix front-end bugs and friction — done

- A trait with no implementation, and integer literals with `_` or out of
  range, no longer produce internal errors.
- Runtime errors report `file:line:column`.
- `bone run` and `bone test` have realistic default limits and `--max-steps` /
  `--max-depth` flags.
- Exceeding the compiler's memory budget reports the real cause.
- Entry-point typing no longer depends on the subcommand.
- `if` without `else` is allowed as a statement.
- A loop that can repeat needs `decreases` unless its function declares the
  `diverge` effect (unchanged rule, clearer message).

### 4. Wasm backend from the typed IR — done

Design and ABI: [docs/wasm-backend.md](docs/wasm-backend.md). The backend
compiles the IR the interpreter executes and mirrors the interpreter construct
by construct. It is correct when `bone run --wasm` matches `bone run` on stdout,
stderr and exit status for every case in `tests/programs/`.

| Stage | Scope |
| --- | --- |
| 4.1 | Module skeleton, failure protocol, `Int64`/`Bool`/`()`, control flow, calls, contracts, `bone build`, `bone run --wasm`, the program corpus and its runner |
| 4.2 | `Text`, records, tuples, enums, `Option`/`Result`, distinct and refined types, patterns, `?`, places, `borrow`/`inout` |
| 4.3 | Capabilities, host imports, hosted entry points, function values, handlers |
| 4.4 | Generics, traits, `bone test --wasm` |

All four stages are in. `tests/programs/wasm-unsupported.txt` is empty: every
corpus case (192 when the backend landed) gives identical output under both
back ends, as do the examples, E6, and `bone test --wasm`. The runner fails if a
case listed there starts working, so the list can only shrink if it is ever
used again.

Left over:

- `--max-steps` with `--wasm` is enforced with engine fuel at a fixed rate per
  step, so step-limit failures are not comparable between back ends.
- The interpreter's value-count and text-size budgets have no Wasm counterpart;
  memory exhaustion is the Wasm equivalent.
- `bone test --wasm` recompiled the module for every test; it now compiles and
  instantiates it once per run.

### 5. Retire the old pipeline — done

The MIR middle end (`src/mir*`, `include/bone/mir*`), the scalar, represented
and checked-`Int64` Wasm emitters, the probe backend and the command that
drove them are deleted, with their unit tests, the two emit CLI tests, the
conformance fixtures only they used (their programs are in the corpus as
`legacy_*` cases), the progress shims under `tests/support/`, and the front-end
entry points only they called. The IR allocation-capture hooks went with them,
so there are no test hooks left: the tests link the same `bone_compiler` library
as `bone`. C under `src/` and `include/` went from 153,988 to 58,138 lines, C
under `tests/` from 112,722 to 20,400, and files under `tests/` from 1,668 to
1,327. The only `slow` test left is `run_cli` in a Wasm build (it launches
`bone` over a hundred times and each Wasm-enabled launch loads the Wasm
libraries, see step 2), so the nightly workflow is gone and the Wasm CI job
runs that build's whole suite.

### 6. Turn on the Binaryen optimizer — done

`-O` on `bone build`, `bone run --wasm` and `bone test --wasm` runs Binaryen's
`-O3` pipeline (shrink level 0, call-free functions up to 40 expressions
inlined); the corpus runs in both modes (`programs_wasm_optimized`, `slow`).
Module bytes without and with `-O`: `game_of_life` 2,187 → 2,468,
`expense_policy` 3,301 → 3,184, conformance `e6` 3,060 → 2,651,
`control_nested_loops` 777 → 690. RelWithDebInfo, 300 million checked
additions: interpreter 90.0 s, Wasm 1.08 s, Wasm `-O` 0.31 s; Fibonacci(30):
6.64 s, 0.16 s, 0.15 s; Fibonacci(35) in Wasm: 0.45 s → 0.25 s.

A mid-level IR of our own is not part of v0.1. It becomes worthwhile when we
want what Binaryen cannot do on linear memory: keeping small aggregates out of
the heap, freeing memory when a value dies, eliding copies, and removing
redundant contract checks. When that time comes, build a lean IR for the
language as it then exists. The old control-flow-graph construction is in the
repository history (`src/mir.c`, last present at commit `6414061`) if any of
it is worth lifting; the pipeline as a whole is not coming back.

### 7. Data layer — done

Design, settled rules and known gaps: [docs/data-layer.md](docs/data-layer.md);
the Wasm representation and in-place update:
[docs/wasm-backend.md](docs/wasm-backend.md).

- **Failure as an effect** came first. The built-in `Result`,
  `ok`/`err`/`some`/`none`, `?` and the `success =>` / `failure =>` qualifiers
  are replaced by `fails<E>`, `fail`, `try`, `recover` and a runtime-checked
  `fails { … when … }` block in both back ends, and `Option` is an ordinary
  generic enum in an embedded Bone prelude ([docs/failure.md](docs/failure.md),
  with the settled rules). The program corpus had 553 cases after this change.
- **Intrinsics and the prelude.** The prelude (`src/prelude.bone`) declares
  the built-in types and functions as Bone declarations; those marked
  `@intrinsic` have no body and are implemented once in the interpreter and
  once in the Wasm backend: `List`, `Map`, `length` of text, lists and maps,
  `to_text`, `to_int`, `get` on a map and `remove`. `get` on a list and `keys`
  are written in Bone. A call to `length` or `get` chooses the prelude
  declaration by the type of its first argument.
- **Text:** `+`, `+=`, ordering by code point, `length`, `to_text`, `to_int`
  returning `Option<Int64>`.
- **`List<T>` and `Map<K, V>`:** values with literals (`[a, b]`, `[k: v]`,
  `[]`, `[:]`), list `+` and `+=`, indexing that is a place and fails out of
  range or on an absent key, `get`, `remove`, `keys`, `length`, and value
  equality; maps keep insertion order. The proposed `empty`, `push`, `set` and
  `insert` functions became literals, `+=` and assignment to `xs[i]` and
  `m[k]`.
- **`for` and quantifiers:** `for` over a list, a map or a range `a .. b`,
  without `decreases`; `all`, `any`, `count` and `sum` in code and contracts
  (contract track C4).
- **Distinct and refined values:** `.value` reads the underlying value; a
  refined type may name an error with `fails`, and `try Type(x)` then fails
  with it instead of stopping.
- **Function values** not bound to a capability are copyable data.

Both back ends update a list, map or text variable in place when no other
holder can see it, so building or updating a collection element by element
takes linear time: 200,000 list appends and two rewrites of every element take
1.87 s in the interpreter and 0.15 s in Wasm (Debug build). The program corpus
went from 564 to 694 cases; C under `src/` and `include/` (with the prelude)
from 59,310 to about 64,350 lines. `examples/game_of_life` now keeps its board
in a `List<List<Int64>>` of any size (93 → 109 lines, output byte-identical),
and `examples/ledger` is new (text, lists, maps, quantifiers in contracts,
recoverable failure).

Left over ([docs/data-layer.md](docs/data-layer.md), "Implementation notes
and known gaps"):

- Map lookup is linear in the number of entries.
- A list or map passed as an `inout` argument is copied in every call that
  writes it, so appending one element per call is quadratic.
- In Wasm, freed memory is reused but a memory never shrinks.
- A refinement predicate that constructs its own type is `BONE-WASM-001` in the
  Wasm backend.
- Nesting loops and quantifiers about 20 deep makes compilation very slow, and
  an expression with thousands of `+` terms hits the compiler's nesting limit
  (both already true of other constructs).
- Not in this step: text slicing, searching, splitting and interpolation,
  bytes, sets, sorting and other library algorithms, closures, methods called
  with a dot, floating point.

### 11. Apply the specification review to the compiler — done

The compiler now implements the reviewed specification (then the Sol specification v0.3).

- Removed: `region` blocks, `modify` blocks, uninitialized `var x: T` with the
  definite-initialization analysis, `open enum` with its fallback-arm rule and
  the open/closed facet in `bone diff`, the `edition` line, `function Type.name`
  declarations, `unreachable because { … }` (plain `unreachable` is implemented
  in both back ends), the contract-ignoring interpreter policy, `bone effects`,
  versioned `bone inspect` schemas and `schemas/`, the interpreter's cleanup
  observer. `region`, `modify`, `open`, `edition` and `because` are ordinary
  identifiers. Named arguments out of declaration order are rejected.
- Simplified: the ownership checker to value semantics (no move tracking for
  data, no partial moves: moving a capability or function field out of a local
  moves the whole local); generics over data only (a capability or function
  type, or one that holds one, is not a type argument; values of a type
  parameter are copyable and comparable), with the capability-provenance
  tracking that existed only for generic types removed; `bone fmt` adds and
  removes trailing commas by the canonical rule.
- Fixed: `Type.name(value)` without such a variant or operation is the
  ordinary `BONE-TYPE-021`, not an internal error; a record, or an enum with no
  base case, that contains itself is rejected.
- Corpus 553 → 552 cases. New codes `BONE-TYPE-030` (named-argument order),
  `-031` (self-containing type), `-032` (non-data type argument); deleted
  `BONE-REGION-001`, `BONE-INITIALIZATION-001`, `BONE-PARSE-005`,
  `BONE-PARSE-023`.

Left over:

- Record-literal fields are evaluated in declaration order, not written order,
  in both back ends (`Pair { y = f(), x = g() }` runs `g` first). The owner has
  not decided record literals.
- A plain block statement cannot directly follow a statement that ends in a
  name: the `{` is read as a record literal on the same line, or is
  `BONE-PARSE-015` on the next.
- The interpreter still takes a move-only value out of its local when the
  checker marked the use as a move, and the IR records that per use
  (`local_use`), with a validator that re-runs the analysis. Under value
  semantics the interpreter could always copy and the field could go.
- `bone contracts --all` does not show the inferred effect row of a private
  function, which `bone effects` did; the row of every declared signature is
  shown.
- Capability provenance that remains, because declared capabilities still
  need it: the origin of each capability and bound operation (sets of entry
  parameters, joined across `if`/`match` and tuples), wrapper sources,
  `authority { result derives_from p }`, and the copy of these checks in
  the effect checker. A capability read back out of a
  record field has no known origin, so its operations cannot be called.

### 8. Remaining language friction

Decided with the owner on 2026-12-14; the decisions are recorded in
[docs/specification.typ](docs/specification.typ).

- **Done: `inout` call-site marker.** `f(inout x)`; a method whose receiver is
  `inout` is called as `inout counter.bump()`, and `try` comes first:
  `try inout account.take(5)`.
- **Done: record update** `e with { field = … }` (SYN-18), also on refined and
  distinct types, whose predicate is checked again; one wrapper level only;
  records holding a capability or a function are rejected. `try e with { … }`
  on a refined type that names an error; `try` covers the outermost operation
  only.
- **Done: variant test** `e is Pattern` (SYN-19), binding no names.
- **Done: grouped imports** `use a.b.{X, Y}` (MOD-3).
- **Done: literal patterns** for `Int64` and `Text`.
- **Done: capability interfaces.** A capability whose operations have no
  bodies is an interface; `capability X: I { … }` implements it, and a wrapper
  is `capability W: I from source: capability S { … }`. Calls on an interface
  dispatch dynamically. `handle … with` is removed (EFF-9) and `handle` is an
  identifier again. `bone run` rejects entry capabilities other than the
  prelude's (BONE-RUN-003). `authority { result derives_from … }` is kept as
  is (EFF-7).
- **Done: interface follow-ups.** Interface dispatch counts as call-graph
  edges in the recursion check, and a call on a wrapper's source counts as
  structural recursion; a trait or interface implementation may declare fewer
  effects than the declaration. Open: `bone_ir_callable_matches_requirement`
  in `src/ir.c` re-derives trait dispatch the checker already decided;
  delete it rather than keep it in step with the checker.
- **Done: a line starting with `-` begins a new match or `recover` arm**, so
  a negative literal pattern needs no comma; parenthesize a subtraction that
  continues onto the next line.
- **Done: contracts on trait methods** (see "Next" above).
- **Dropped:** a dot call on ordinary functions (SYN-10). Trait methods are
  the only dot calls.
- **Deferred past v0.1:** effectful callbacks (EFF-3), and lambdas that use
  capabilities.

- **Done: failure, second revision.** A `fails` line with `when` is a guard
  that makes the function fail on entry, in written order, so the body no
  longer restates it; a `recover` arm may bind a whole error by type or take
  the call's result in a success arm ([docs/failure.md](docs/failure.md)).

Failure, known gaps ([docs/failure.md](docs/failure.md)):

- A host-provided capability operation cannot declare `fails<E>`, so the host
  cannot raise an error.

Known smaller issues, to fix alongside:

- Compile time grew quadratically with the number of functions (9,000
  functions took about 16 s in a debug build). Done: name lookup, local and
  type interning, Wasm unit and text interning and per-function state no
  longer scan or clear whole-program tables. `bone check` of 9,000 functions
  takes 0.35 s in a debug build; `bone check` and `bone build` of 27,000
  functions in 270 modules take 0.5 s and 0.9 s in a release build (35 s and
  38 s before; packages whose functions read record fields stopped at the
  compiler's arena limit from about 3,000 functions).

### 9. Packaging

- Path dependencies between packages. Done: a `bone.package` manifest names
  dependencies by path, `use ledger.book.Account` reaches a dependency's
  public declarations, a package reached twice is loaded once, cycles are
  refused, implementations stay in the package of their trait or type
  (`BONE-TYPE-040`), and a dependency's identities are qualified by its
  directory relative to the root. A built module no longer reads any
  source, the root's or a dependency's (the self-describing module below).
  Still to do: `bone merge` does not merge manifests.
- A JavaScript host shim so built modules run in Node and browsers. Done:
  `host/bone.mjs`, one dependency-free ES module (docs/wasm-backend.md,
  "JavaScript host"): it reads the description, converts JavaScript values to
  the entry's parameter types, serves `Console` and `Configuration`, and
  throws failures with `bone run`'s code, message and location;
  `programs_js_host` checks corpus programs through it under Node.
- Stable, documented export names and failure codes for built modules.
  Done: docs/wasm-backend.md, "Module interface" (version 1): entry export,
  memory and `bone_alloc`, failure globals and numbered codes, the imports
  `bone:argument`, `Console.write` and `Configuration.read`; no WASI needed.
  The module checks the refined values among its arguments itself, as the
  interpreter does, so a host only places values.
- A built module that describes itself. Done: the custom section `bone` holds
  a description (entry parameters and their types, file and line tables,
  frame size) instead of the source and compiler identity; `bone run
  module.wasm` needs no front end, and `bone run --wasm` runs the same
  module the same way. `bone build` refuses entry points taking capabilities
  the host does not supply.

### 10. Workspace cleanup and merge

- Merge `v0.1-dev` to `master` and push, once the owner agrees.
- Done: the language is renamed from Sol to Bone, since `.sol` collides
  with Solidity's file extension. The rename covers the binary (`bone`),
  the file extension (`.bone`), the manifest (`bone.package`), the
  prelude module (`bone.prelude`), the `bone_` / `BONE_` prefixes, the
  diagnostic codes (`BONE-…`), JSON schema names, the Wasm custom section
  and import module (`bone`), and the JavaScript host (`host/bone.mjs`).
- Done: the previous team's worktrees and branches are removed, and the
  handoff archive is out of the repository's `.git` directory.

### C1. Compact contract view

`bone contracts <file|package>` prints the checked program with implementations
removed: type declarations in full, and for every function, capability
operation and trait method its signature, effects, `requires`, `ensures`, and
stable identity; refined types keep their predicates; tests appear by name.
Public declarations by default, everything on request, or one declaration and
what it depends on. The output is readable Bone-like text, not JSON
(`bone inspect` output is about twenty times larger than the source it
describes). A summary reports the size of the view against the source and how
many public functions state a postcondition.

Status: done. `bone contracts [--all] [--stats]` shows public declarations
plus what their contracts depend on, or everything; size and postcondition
summary, and contracts that say nothing, on stderr.
`bone contracts <package> <target>…` shows the named declarations and the
types and contract helpers they depend on, transitively; `--calls` adds the
contracts of what the targets' bodies call, one level.

### C2. Trustworthy contracts

- Done: `invariant` and `decreases` are checked at run time in both back
  ends (specification, Loops), and so is a recursive function's
  `decreases` measure (specification, Recursion). A function on a cycle of
  calls needs a measure or `diverge` unless it recurses only on parts of a
  parameter, so a function without `diverge` ends. Implementation methods
  and capability operations with a body take a measure too.
- Done: `bone contracts --evidence` runs every function that states a
  contract on its test calls and on generated inputs that satisfy `requires`,
  and prints above it whether the contract held, broke or stopped on a
  defect, with an input that shows it. The specification (Evidence status)
  defines what "checked" means for each kind of clause.
- Done: generated inputs start with boundary values (0, 1, -1, the least
  and greatest `Int64`, empty texts, lists and maps, and the values at and
  next to the bounds a refinement states against integer literals, also of
  `length(self)`); the input shown for a broken contract, a defect or a
  difference is shrunk while it fails the same way; `--seed N` on
  `bone contracts --evidence`, `bone diff` and `bone patch` draws other inputs
  and is named in the report (CON-16).
- Done: `bone contracts --stats` names public functions with no postcondition
  and conditions that say nothing: constant ones, and ones that restate the
  refinement of a result or parameter type (specification, Contracts that
  say nothing). The rules are syntactic; nothing is run to find these.

### C3. Contract delta

`bone diff <old> <new>` compares two checked packages and reports, per stable
identity: declarations added, removed or changed; signature, effect and
capability changes; contracts strengthened, weakened or changed in a way the
tool cannot classify. Anything it cannot decide is reported as unknown.

The facet lines say how a contract changed. The rest of an entry answers, in
this order, whether the new code honors the contract, whether it behaves as
the old code did, and, only where those leave a question, what the changed
lines are.

Honored: when any declaration differs, each changed or added top-level
function is run in the new version on inputs its `requires` admits, with
every contract checked as it runs: the calls the package's own tests make to
it, and up to 200 generated inputs, boundary values first, the same on every
run unless `--seed` asks for others. Each distinct
input counts once, and the line says how many came from the tests.
The entry says `contract honored on n generated inputs`, `contract broken on
b of n` with an input and the contract that stopped it (naming the function
when it is one it calls), or, for a function without `ensures`, that there
was nothing to check. An input the new version stops on is given to the old
version too, and what the old version also broke is reported as `as before
the change`: a hole in the contract, not the work of the change.

Behavior: every top-level function both versions have with the same signature
is run in both on the same inputs (test calls first, then generated ones),
and a changed function is
reported as `differs`, with an input and what each version did with it, `same
on n generated inputs`, or `not compared` with the reason; an unchanged
function that behaves differently because of what it calls is listed as
`affected`. Under a difference the report says what the contract makes of it:
on how many inputs the new version broke a contract, refused the input or
stopped on a defect, and on how many it did something its contract allows.
A difference of the last kind is one the contract is silent on: wanted, or a
sign of what the contract should state.

Source: the changed lines of a declaration whose implementation,
documentation or comments changed, and the whole source of an added one. A
changed body is settled when the versions behaved the same and no contract
was newly broken; its lines are then left out (changed documentation is still
shown). A settled function that broke no contract at all and changed nothing
else has no entry: one summary line names it. So the report lists only the
functions that differ, break a contract, changed their contract, signature
or effects, or were not checked. `--source` shows every entry and block,
`--no-source` no source lines. `--no-behavior` turns the runs off, and `bone
patch` and `bone merge` print the facet lines and summary alone.

Size: over the 38 recorded changes of the two experiments the report was
1.49 times the text diff for the median change (7 of 38 smaller) and is now
0.96 (20 of 38); over the second experiment's twenty changes, 1.24 and now
0.77 (15 of 20). The pilot's one-hunk changes still get a larger report
(median 1.36), because one example input with what each version did is as
large as their diff. No broken contract, difference or contract line was
dropped. The table and what the report no longer prints are in
[the contract-review results](experiments/contract-review/RESULTS.md#after-the-experiment-report-size-c3);
`experiments/report_size.py` measures it again.

Inputs come from the parameter types, the literals of the function and what
it calls, values already in the input, and functions of the same program that
return the type. All of it is evidence, not proof.

On the eighteen review changes of the contract-view pilot, a newly broken
contract was reported for five of the nine bad changes and for none of the
nine good ones: the three whose body breaks a contract, the new precondition
that stops two callers, and one regression that breaks a postcondition on two
malformed inputs. The three regressions the pilot called invisible are
reported as differences the contract is silent on, each with an input; the
two remaining bad changes are bad in how the contract changed, which the
facet lines show. Three good changes differ where the contract allows it: two
add a feature, and one differs only on calendars that break an invariant no
contract states. Several functions of the pilot packages break their own
contracts on generated inputs in both versions, because the packages rely on
invariants of their records that no `requires` states. The table is in
[the pilot's results](experiments/contract-view-pilot/RESULTS.md).

Inputs from the tests were added before the second experiment, when its two
packages were written with their data invariants stated as refined records:
generation alone ran 26 of their 261 comparable functions on fewer than 50
inputs, several on none that returned, because a random record seldom
satisfies an invariant such as "the total is the sum of the lines". The values
the tests build are well formed, and with them no function is short of inputs
except those whose whole domain is smaller (an enum's names).

Limits: a function that takes a capability or a function value is not run;
methods are not run; generated inputs are random, not derived from the code's
branches, so a broken contract or a difference on a rare input can be missed
(one of the pilot's regressions showed on 1 input of 200); a full report for a
3,500-line package takes about a minute, because every function is compared; there is no
shrinking of the input shown beyond preferring the shortest; "honored" for a
weak `ensures` says little, and the report does not yet say when an `ensures`
is weak (C2).

Next:

- Done: reviewers given this report decided as well as reviewers given the
  source and a text diff, and used as much context (C5,
  [experiments/contract-review](experiments/contract-review/RESULTS.md)),
  partly because the report was larger than the diff. It now leaves out the
  changed lines and entries the runs settle, and is smaller than the diff
  for the median change (Size, above). Whether that saves a reviewer's
  context is for the next experiment to measure.
- State the invariants of data in the packages measured next. A refined type
  over a record (`refined Line where self.allocated <= self.requested`) says
  once what every function otherwise has to repeat in `requires`, and the
  generator then builds only values that satisfy it. The pilot packages did
  not, which is why their contracts break on generated records.
- Done: the check runs on its own, outside a diff, as
  `bone contracts --evidence` (C2).
- Give `bone patch` and `bone merge` the same lines for the declarations they
  touch.

### C4. Stronger contracts over data — done

Done with the data layer (step 7): the quantifiers `all`, `any`, `count` and
`sum` over lists, maps and ranges in contract expressions, pure helper
functions usable in contracts, and reading the underlying value of distinct
and refined types with `.value` ([docs/data-layer.md](docs/data-layer.md)).

### C5. Measure the thesis

Run maintenance tasks and review decisions with agents given only the contract
view against agents given the full source, on the example programs and on
purpose-built tasks. Record correctness, tokens consumed, and how often the
implementation had to be opened. Negative results count.

Status: a pilot has been run, 54 runs on three purpose-built packages, with the
protocol fixed in advance
([experiments/contract-view-pilot](experiments/contract-view-pilot/RESULTS.md)).
By its own rule the result is inconclusive. Both arms got every question,
review and maintenance task right, so the pilot could not measure a difference
in accuracy. The Contract arm used 7% more tokens than the Source arm, not
fewer: the packages were too small for the view to matter, the view with
target lines was about 70% of the source, and every Contract-arm run opened at
least one implementation (about 9% of a package's declarations per run).

What the pilot says to do before measuring again:

- `bone diff` reports "behavior: unknown" for every changed body, so no change
  to a body can be reviewed from the delta. Done since: the delta shows the
  changed lines of a declaration whose implementation or documentation
  changed, and the source of an added one; it runs each changed function
  against its contract and the old and new versions of every function
  against each other on generated inputs; and it shows source only where
  those leave a question (C3).
- Target and fingerprint lines are 38% of the `--targets` view. Leave them out
  of the default view and fetch them for the declarations a patch touches.
- Show each file's `use` lines and the values of constants in the view; let
  `bone patch` add a `use` line; add a query for every `match` and `recover`
  on an enum.

Second experiment, review only: 160 runs on two packages of about 3,500
lines, twenty changes, Opus and Haiku, two repetitions, with the protocol
fixed in advance
([experiments/contract-review](experiments/contract-review/RESULTS.md)).
By its rule the result is inconclusive. Accuracy was at the ceiling in both
arms (Source 79 of 80, Contract 80 of 80; the one miss a Source-arm Haiku
review approving a loosened failure clause). The context the rule required
to halve did not move: net of the first request, the Contract arm used 1.01
times the Source arm's. Neither arm read the packages. A reviewer with a text
diff reads the diff and searches for what it touches, which is as small as
the report; and 74 of 80 Contract runs opened source anyway.

What it says to do before measuring again:

- Done: make the report smaller than the diff (C3, above).
- Use changes a careful diff reader gets wrong some of the time: larger
  changes, and defects whose effect is far from any changed line. Neither
  experiment could separate the arms on accuracy.
- Add an arm with both the source and the report, to measure what the report
  adds for a reviewer who reads the code anyway.

### C6. Semantic patches

Changes are addressed to declarations by identity instead of to line ranges,
and are rejected when the code they were written against has changed.

- `bone show <package> <target>` prints one declaration's full source and its
  fingerprint. A target is a stable token, a semantic ID, or `module::name`.
  This is the "open the implementation" step, so its use can be counted.
- `bone patch <package> <patch-file>` applies a patch atomically. A patch is a
  list of operations — replace a declaration, add one to a module, remove one —
  each naming its target and, for replace and remove, the fingerprint it was
  written against. The patch format is plain text with the new declaration as
  literal source, not JSON-escaped.
- Applying means: verify every fingerprint, splice the declarations by span,
  format, re-check the whole package, and write files only if the check passes.
  The result reports the contract delta (C3) of the change. `--dry-run` reports
  without writing.
- Two patches that touch different declarations do not conflict; a real
  conflict surfaces as a stale fingerprint or a failed check.

The first version is in: `bone show`, `bone patch`, and `bone contracts --targets`
for obtaining targets and fingerprints without opening bodies. Known limits:

- Done: `bone patch` reports the behavior lines of `bone diff` (C3) for the
  declarations it touches, and rejects a patch that newly breaks a contract
  unless given `--accept-broken`. `bone merge` does not run the check yet.
- Not yet measured: both review experiments (C5) used `bone diff` and the
  contract view; none has tested whether writing changes as patches by
  identity helps a writer.
- Contract clauses are compared as text, so an equivalent rewording is reported
  as changed (unknown).
- Private declarations cannot carry `@stable`, so renaming one is a removal
  plus an addition. Members, methods and locals have no identity and are
  matched by name.

Later, once the above is in use: structured operations that need no new body
(rename, add or remove a contract clause, change an effect row). Edits
anchored inside a function body are not planned; replacing the
whole declaration covers them.

Needs: identities for private declarations that are usable as targets (they
exist, but do not survive a rename), and a canonical fingerprint of a
declaration.

### C7. Declaration-level merge

The goal of semantic patching is that line-based merging of Bone code goes away:
two changes are combined by what they do to declarations, and a conflict is a
statement about the program, not a pair of text hunks.

- `bone merge <base> <ours> <theirs>` performs a three-way merge by declaration
  identity. A declaration changed on one side is taken from that side; added
  and removed declarations are carried over; imports are recomputed from what
  the merged declarations use; the result is formatted and checked.
- Conflicts are reported in program terms: both sides changed the same
  declaration (shown with each side's contract delta); one side changed a
  signature or contract that the other side's new code depends on (found by
  checking the merged program, which a text merge cannot do); or both sides
  added a declaration with the same identity.
- Git integration: a merge driver (`*.bone merge=bone` in `.gitattributes`) so
  `git merge` and `git rebase` delegate Bone files to `bone merge`. Git remains
  the transport and history store; its line-based merge is no longer used for
  Bone code.
- Not solved by this step: two changes to the body of the same declaration
  still conflict and need a decision, and content outside declarations
  (comments not attached to a declaration, declaration order within a file)
  needs a deterministic rule rather than a merge.

Status: the first version is in, described in [docs/merging.md](docs/merging.md).
`bone merge <base> <ours> <theirs> -o <dir>` merges packages, reports conflicts
with each side's contract delta, and reports a merged package that does not
check as a semantic conflict naming the side that last changed each failing
declaration. `bone merge-file` is the parse-only single-file form used as the git
merge driver, with declaration-granularity conflict markers. Deviation from the
plan above: `use` lines are merged three-way as a set per file rather than
recomputed from what the merged declarations use.

Later: record history as a sequence of patches with their contract deltas, with
source files as a rendering of that history rather than the thing being merged.

## Decisions taken

- **No formal validation regime.** A change is done when it works, has a test
  and the fast suite passes. BR1 and the pinned-evidence tests are dropped.
- **The interpreter defines the semantics**, and the Wasm backend is tested
  against it differentially.
- **The backend compiles the typed IR directly.** The MIR pipeline is removed
  rather than maintained (step 5), with no tag or archive kept for it or for
  the BR1 work; see step 6 for when a mid-level IR returns.
- **WebAssembly is the first target, not the only one.** Native back ends for
  ARM and x86 are left open. LLVM is ruled out as a dependency. No route is
  chosen; the candidates are ahead-of-time compilation of built modules with
  a Wasm engine (works today), emitting C, a small code-generation library
  such as QBE, or back ends of our own. Adding a second back end is the point
  at which a shared lowered form between the typed IR and the emitters is
  introduced, so each construct is not lowered twice.
- **Failure is an effect, not a value.** `Result` and the compiler-known
  `Option` are replaced as designed in [docs/failure.md](docs/failure.md);
  implemented in both back ends (step 7).
- **Work is published on the `v0.1-dev` branch** until the old pipeline is
  gone; `master` moves after that.
- **Every value is one 64-bit slot** in the Wasm representation; aggregates are
  immutable heap objects. Simplicity now, with unboxing left for later.
- **Memory is reference counted** in Wasm: an object is freed when its last
  reference goes, and the heap is reset per entry call (decided 2026-12-14).
- **The specification review is approved.** Every feature of the previous
  specification was kept, simplified, deferred or cut; the specification
  (v0.3 at the time, now v0.1 of Bone, whose version is the language's)
  describes the result, with the cuts in its Appendix B and the deferrals in
  its chapter "Later"; its Appendix C lists the changes since v0.3. Step 11
  applied the review to the compiler.
- **The language model is value semantics.** Data is copied; aggregates are
  immutable; mutation is local to `var` bindings and `inout` parameters; only
  capabilities and bound capability operations are move-only; other function
  values are copyable data. There are no reference values, lifetimes, destructors or
  user-visible memory management.
- **Type parameters range over data only.** A capability is never a type
  argument: data and capabilities obey different laws, and authority inside a
  `T` is authority the signature does not show. Abstraction over capabilities
  is done with capability interfaces and the effect-row parameter.
- **An entry point's parameters are the program's inputs.** Capability
  parameters are supplied by the host; every other parameter, of any data
  type, takes one program argument in order (`Int64` in decimal, `Bool`,
  `Text` as given, anything else in Bone literal syntax, refinements checked),
  and a final `List<T>` takes the rest. A bad argument is a usage error (exit
  2) before the program starts. This replaced entry points that took one or
  two `Int64` values from a dedicated flag, and the `Arguments` capability;
  the materials in `experiments/` need the compiler at commit `0af7047`.

## Not in v0.1

Solver-backed proofs, ghost state, units, concurrency, protocols, transactions,
durable workflows, unsafe/FFI, a native back end (left open for later, see
"Decisions taken"), memory reclamation within an
entry call, closures, edits anchored inside function bodies, and the later
stages of the workflow in the notes: change contracts, evidence bundles,
architecture policy and runtime effect tracing. The specification
(`docs/specification.typ`) describes the language as decided and gives the
implementation status of each feature; its chapter "Later" and Appendix B list
what is deferred and what is not part of Bone.
