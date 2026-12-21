# The front end in Bone

The start of Bone's compiler written in Bone (ROADMAP, "Now: self-hosting",
step 2): a lexer and a recursive-descent parser for the whole
grammar, which build a syntax tree of Bone enums and records with byte spans,
the name resolution that follows them, the type checker, the effect
checker, the contract checks and the checks of IR lowering. They follow the
C front end (`src/lexer.c`, `src/parser.c`, `src/package.c`, `src/hir.c`,
`src/typecheck.c`, `src/effectcheck.c`, `src/contract.c`, `src/ir.c`,
`src/ownership.c`, `src/ir_recursion.c`) closely, so that the two
accept the same files and report the same errors.

`bone.package` confines the host's capabilities to the modules that load
programs, print reports and write modules: the lexer, the parser, the
resolver, the type checker and the back end can hold none of them.

- `lexer.bone` (`lexer`): the token kinds of `include/bone/token.h`,
  `token_at` and `lex`, which returns the tokens and every error of the
  lexer.
- `syntax.bone` (`syntax`): the tree.
- `parser.bone` and `parse_*.bone` (`parser`): `parse`, which returns the
  tree of a file or fails with all its errors, as the C compiler reports
  them: those of the lexer first, then those of the parser. The parser
  records an error in its state and goes on; where the C parser gives up on
  a type, a pattern or a declaration header, it marks the parse abandoned,
  which makes the next token read as the end of the file, so that the
  functions in between return placeholders (`Expr.error`, `Pattern.error`,
  `Type.error`) without reporting more, until the function that recovers
  (at the next declaration, member, method or match arm) clears the mark
  and skips tokens as the C parser does.
- `format.bone` (`format`): `format_source`, the file as `bone fmt` prints
  it, and `format_parsed`, the same from a file already parsed. Like
  `src/formatter.c`, it lays out the source's tokens and comments
  and takes from the tree what the tokens alone do not say: which lists may
  end with a comma, which `-` and `!` are unary, which `<` and `>` compare,
  where a list or an iteration pattern begins, and the names of import
  groups, which it sorts. It checks its own output, as `src/formatter.c`
  does: that it lexes and parses, keeps the tokens but trailing commas, and
  formats to itself, and reports `BONE-FMT-001` when it does not.
- `load.bone` (`load`): `load`, which reads a lone file, or a package
  directory with its modules and the path dependencies its `bone.package`
  names, and the prelude, in the order `bone check` reads them, and parses
  each file. It keeps each manifest with its `confine` and `deny` lines;
  a malformed line stops the load, as in the C loader.
- `resolved.bone` (`resolved`): what resolution finds. Like the C HIR it is
  a set of flat lists that refer to one another by index: the declarations,
  the locals (parameters, bindings, pattern names, captures), and each name
  written in the source with the declaration, local, builtin, type
  parameter or `Self` it names.
- `resolver.bone` and `resolve_bodies.bone` (`resolver`): `resolve`, which
  runs the phases of `src/hir.c` in the same order and reports the same
  `BONE-RESOLVE`, `BONE-ENTRY`, `BONE-IDENTITY` and `BONE-MATCH-003`
  diagnostics. Names are looked up innermost binding first, then the
  declarations of the module, the file's imports and the public prelude.
- `types.bone` (`types`): `Ty`, the type of a value as the checker knows
  it, and the operations on types that need no checker: substitution,
  equality up to unknowns, effect atoms.
- `typecheck.bone` (`typecheck`): `check_types`, which runs the phases of
  `bone_type_check` in the same order: declarations, written types,
  traits and implementations, contracts, bodies (callees first, then
  reported in declaration order), inferred errors, and the checks after the
  bodies. It returns the diagnostics and the type of each expression and
  local. Beside it `type_rules.bone` (written types, assignability, traits,
  method lookup), `type_expressions.bone` (expressions), `type_calls.bone`
  (calls, constructions, error sets), `type_blocks.bone` (blocks, bindings,
  `match`, patterns, `try`, contracts, settling errors),
  `type_patterns.bone` (the analysis of patterns: exhaustiveness,
  unreachable arms and alternatives, and whether a pattern matches every
  value), `type_authority.bone` (where each capability value comes from:
  the entry parameters it may derive from, and the checks of declared
  authority) and `type_survey.bone` (the walk that finds lambdas, calls
  and names before the bodies are checked). `type_effects.bone`:
  `check_effects`, which checks the types and, when they check, runs
  `bone_effect_check`: the rows functions, operations and methods declare,
  the rows inferred for functions, lambdas and tests without an effects
  clause (component by component of the call graph, as the C checker
  orders them), the effects of each call and `panic` against the row of
  its caller, function values given for callbacks, and calls of functions
  with an effect parameter. `type_contracts.bone`: the checks of
  `src/contract.c`, which `check_effects` runs at the end of the effect
  checker (the guards of arms and the bodies of quantifiers) and, when the
  effects check, after it (contract conditions and loops).
  `type_boundaries.bone`: the boundary check of `src/boundary.c`, which
  runs once the types check and, when it reports anything, stops what
  follows: it resolves the manifests' lines (`BONE-BOUNDARY-003` to
  `-005`), then reports each declaration that holds a capability where a
  line does not allow it (`-001`) and each capability given as an
  interface that may be held where it may not (`-002`), with the line as
  second location.
  `lowering.bone`: `check_lowering`, which runs `check_effects` and, when
  the effects and contracts check, what `bone_ir_lower_scoped` reports:
  values dropped in statement position (`BONE-TYPE-043`) and calls that
  take by `inout` what is not a local place, then
  `ownership.bone` (`src/ownership.c`, `BONE-OWNERSHIP-001` to `-006`),
  then, when both find nothing, `recursion.bone` (`src/ir_recursion.c`,
  `BONE-CONTRACT-006` for recursion, `-007` when its search reaches the
  compiler's limit).
- `check.bone` (`check`): `check_paths`, the `--resolve`, `--references`,
  `--types`, `--typed`, `--effects` and `--ownership` modes of the entry.
- `report.bone` (`report`): `--check`, what `bone check` runs. It loads,
  resolves, checks and lowers each path (`lower_build` in `lower.bone`
  stops at the first check that reports errors, as `check_lowering` does)
  and prints `@@ path load 1` and the message, `@@ path errors N` and the
  diagnostics as `bone check` prints them, for people or with `--json` as
  `bone.diagnostic/1` objects with their spans and secondary locations, or
  `@@ path checked N` and its summary. `--shown=P` names the files as the
  user wrote the path P, the C front end's way: the root package's files P
  followed by their path in it, a dependency's the path its manifest gives
  joined to the name of the package that names it, with `.` and the
  components `..` cancels left out; the compiler then reads from `/`, and
  the path it is given is below it, the path P resolves to. A package is
  the directory its path resolves to, after symbolic links (the
  specification's Packages section), which the compiler cannot find out
  through a `ReadDirectory`, so the host resolves the paths: it gives the
  root package's resolved path, and the entry's `resolution`, a
  `Configuration`, answers the key `/PATH` with the path PATH resolves to,
  each `..` taken as the operating system takes it, or why it cannot be
  resolved. `load` asks it for each dependency's path, so it knows a
  package by one path however it is reached. Run as a program, with no
  such configuration, the compiler joins the paths of dependencies as
  written. `--build` and `--build-tests` take the same options and print
  the same `load` and `errors` sections. `--format`, what `bone fmt` runs,
  takes them too: it loads the program as `--check` does, prints the same
  `load` and `errors` sections when the load fails, and otherwise `@@ path
  formatted N` and an entry for each file of the root package: the file as
  it was read and, when formatting changes it, the file formatted, or the
  errors that stop the formatter, after which it stops. The host prints the
  file of `bone fmt --stdout`, names the files `--check` finds not
  formatted, and writes those that change all or none.
- `digest.bone` (`digest`): SHA-256, for fingerprints, and the semantic
  identities of declarations (`bone.semantic-id/1`, 64-bit products taken
  with their overflow discarded, as C's unsigned arithmetic does).
- `declarations.bone` (`declarations`): the declaration index the contract
  tools share: each file of the root package as
  `format.bone` formats it (the author's text when the formatter declines),
  and each top-level declaration's kind, name, `@stable` token, identity,
  span with the `///` lines above it, implementation bodies, text and
  fingerprint; the targets of `bone show` and their candidates.
- `tools.bone` (`tools`): `tool_main`, the contract tools as modes of the
  entry: `--show`, `--contracts`, `--diff`, `--patch`, `--merge` and
  `--merge-file`. The host gives each package or file the user names as two
  arguments, the path written and the path it resolves to (or why it does
  not resolve), and files it reads itself, such as a patch, in memory beside
  the prelude. A tool prints records the host carries out in order: text
  for standard output and standard error, files to rewrite, which the host
  writes all or none, and the exit status.
- `contract_view.bone` and `contract_vacuity.bone` (`contract_view`,
  `contract_vacuity`): `bone contracts`, the compact contract view of the
  public declarations (`--all`, `--calls`, `--targets`), and `--stats`, with
  the conditions that say nothing.
- `contract_diff.bone` (`contract_diff`): `bone diff`, the contract delta
  between two versions of a package, declaration by declaration, with the
  boundary and holds changes, which `patch` and `merge` also report.
- `patch.bone` (`patch`): `bone patch`, which applies a patch's operations by
  declaration identity, formats and checks the patched package, and has the
  host write it all or none.
- `merge.bone` (`merge`): `bone merge` and `bone merge-file`, the three-way
  merge of packages by declaration identity and of single files, with the
  merged package checked before the host writes it.
- `main.bone` (`main`): the entry. It reads each file named on the command
  line below the directory `source` and prints `@@ path ok N` and the N
  bytes of the formatted file, or `@@ path error N` and N lines
  `line:col: error[CODE]: message`. After `--resolve` it loads and resolves
  each named package directory or file instead and prints `@@ path load
  MESSAGE`, `@@ path parse N` or `@@ path resolve N` and the errors;
  `--references` adds `@@ path references N` and every resolved name.
  `--types` checks the types of each build that resolves and prints `@@
  path types N` and the errors, and when there are none `@@ path
  boundaries N` and the errors of the boundary check, each followed by `
  | file:line:col` of the manifest line it breaks; `--typed` adds `@@ path typed N` and the
  type of each expression and local outside the prelude, and `--effects`,
  when the types and the boundaries check, `@@ path effects N` and the errors of the effect
  checker, then `@@ path rows N` and the row of each function, lambda and
  test outside the prelude, and when the effects check `@@ path contracts
  N` and the errors of the contract checks. `--ownership` is `--effects`
  followed, when the contracts check too, by `@@ path ownership N` and the
  errors of IR lowering.
  The prelude is read from a second directory, `prelude`, which holds
  `prelude.bone` (`src/` in this repository): the C compiler embeds the
  prelude, but a Bone program can only read what it is granted.
- `tests.bone`: the package's tests.

`examples/lexer` uses the lexer as a dependency.

## Running it

```sh
bone run compiler --dir=source=. --dir=prelude=prelude --dir=out=build -- examples/json/main.bone
bone run compiler --dir=source=. --dir=prelude=prelude --dir=out=build -- compiler/parser.bone compiler/syntax.bone
bone run compiler --dir=source=. --dir=prelude=prelude --dir=out=build -- --resolve compiler examples/json
bone run compiler --dir=source=. --dir=prelude=prelude --dir=out=build -- --types compiler examples/json
bone run compiler --dir=source=. --dir=prelude=prelude --dir=out=build -- --build tests/programs/cli_exit_42
bone run build/tests_programs_cli_exit_42.wasm
bone test compiler
```

`tests/compiler_front_end.py` (CTest `compiler_front_end`) runs it over every `.bone` file of the corpus, the examples, the prelude and
this package, and over two altered copies of each, and compares the result
with what `bone fmt` printed and every diagnostic of the C compiler's lexer
and parser, in order, as `tests/record_verdicts.py` recorded them in
`tests/verdicts/`. On 989 files and their 1978 altered copies, every result agrees.
With a Debug build on macOS x86-64 the 989 files take about 17 s of runs in
WebAssembly (four runs, as a run takes at most 256 arguments). On a file
that is not UTF-8 `parse` lexes the text with each byte that is not part of
a well-formed character read as `?`, so that the lexer reports each such
byte as the C lexer does and the parser goes on.

`tests/compiler_resolver.py`, run by `tests/compiler_checks.py` (CTest
`compiler_checks`), resolves every file of the same corpus on its own, and every package
directory of `tests/programs`, `examples` and this package, and compares the
verdict and the diagnostics with what `bone check --diagnostic-format=json`
reported, as recorded in `tests/verdicts/`: the stage that stops (loading,
lexing and parsing, or resolution), the message of a load error and, for
the first two stages after loading, every error in order. It does the
same for two altered copies of the trees: with the first `use` line of each
file removed, and with the last declaration of each file written twice. On
907 files and 506 packages, and their altered copies, every result agrees.
With a Release
build on macOS x86-64 resolving this package takes 0.33 s in WebAssembly;
`bone check compiler` takes 0.04 s.

The resolver reports `BONE-RESOLVE-004` where an expression lies 256
levels deep, counting levels as the C resolver does: parentheses are not a
level, a block is, and each binding test that a condition joins with `&&`
is two, as the C parser rewrites `x is p && rest` to a `match`. A load
error's message names the reason the host gives for a file error in the
words of the C library's `strerror`. What it does not compare: dependencies
given as absolute paths or paths outside the directory `source`, which
`load` cannot read.

## The type checker

`src/typecheck.c` is ported in four stages, each checked against the C
compiler before the next begins:

1. Types of declarations and expressions: written types, traits and
   implementations, calls and inference, records and enums, blocks and
   bindings, patterns as far as they bind and type their names, contracts,
   and the errors a function can fail with (`fail`, `try`, recover arms,
   `fails` clauses). Done.
2. `match`: exhaustiveness, unreachable arms and alternatives, `is` tests
   that always hold, and the limits of that analysis (`BONE-MATCH-001`
   for those, `BONE-MATCH-002`, `BONE-MATCH-004`, `BONE-FAIL-005`). Done.
3. Effects and capabilities: where a failure may occur and whether it is
   declared or handled (`BONE-FAIL-001` to `-004`, `-008`, `-009`), and the
   authority of capability values (`BONE-AUTHORITY-001` and the
   `BONE-TYPE-015` authority messages); then `src/effectcheck.c`. Done.
4. Contracts and ownership: (a) `src/contract.c`, done; (b) what
   `src/ir.c` checks: dropped values, ownership and recursion. Done.

Stages 1 to 4 report everything the C type checker, effect checker,
contract checks and IR lowering report. Not ported: the effect checker's limit of 256 nested expressions
(`BONE-EFFECT-004`), and its rule that an expression is visited once per
walk, which only matters to a tree that shares nodes. Failure sites are
recorded as the C checker records them, call by call with the `try`
written before it, and judged once every function's errors are known.
The authority of a capability is the list of entry parameters it may
derive from, joined across the branches of `if` and `match`, kept for
each expression and local. `type_patterns.bone` follows `bone_type_match_useful`
step for step, with the same limits (64 levels, 8192 steps and cells), so
that it gives up where the C analysis does. Its matrix holds the patterns of
the syntax tree, a wildcard being none; a variant pattern's constructor is
found by its name in the enum of its column's type, where the C checker
keeps the variant it resolved, and an alternative is known by its span.

`tests/compiler_typecheck.py`, run by `tests/compiler_checks.py` (CTest
`compiler_checks`), checks every file and package of the corpus, and four altered copies of
the trees (the first `use` line removed, the first `Int64` written `Bool`,
the first `true` written as a text, the last arm of the first `match` whose
arms each take a line removed), with both checkers. Of the units the C
compiler resolves: (a) when the C type checker reports nothing, the Bone one
must report nothing: 3709 of 3709 agree; (b) when the C type checker reports
errors, the Bone checker must report the same errors in order: 2544 of 2544
agree; (c) no unit has errors of a later stage. For each of the 455
packages the C compiler accepts, the type of each of 158039 expressions and
16271 locals agrees with `bone inspect` (which shows type parameters,
operations and trait methods by kind only). Then, on each of the 987 units
of the corpus whose types check, the effect checkers report the same errors
(`tests/programs/effects_rejected` holds 21 of them), and in each of the 455
packages the C compiler accepts, the 3100 rows of functions, lambdas and
tests outside the prelude agree with `bone inspect`: whether each is
inferred, whether it ends in an effect parameter, and its atoms in order.
(The comparisons of types, references and rows with `bone inspect` ended
with stage 1 of `docs/design/retire-c-front-end.md`.)
`tests/programs/authority_rejected` holds the authority errors, of which
the rest of the corpus has none. With a Release build on macOS x86-64,
loading, resolving and checking the types of this package takes 1.26 s in
WebAssembly (1.22 s before stage 3), and with its effects 1.38 s;
`bone check compiler` takes 0.1 s for every phase.

The boundary check is compared in the same trees on every unit whose types
check: the same errors in order, each with the location of the manifest
line it breaks (`tests/programs/boundary_*` hold the cases). It collects
what declarations hold from the checker's tables as `src/boundary.c` does
from the C ones; an expression's declaration is the one whose text holds
it, where the C HIR records an owner.

Stage 4a, `type_contracts.bone`, checks what `src/contract.c` checks, in
the C order. A predicate written in another (a guard, a contract
condition, a loop invariant or measure, or the body of a quantifier) is
walked once, with the outermost; the body of a lambda is a function body,
not part of the predicate it is written in, so the walks do not enter it,
and the predicates and loops in it are checked on their own. At the end of
the effect checker, the guard of each arm, then the body of each
quantifier, not written in another predicate, is walked as a contract
predicate, and what it may not do is reported with the codes of any
other predicate. When the effects check, each contract condition (requires, ensures, the guard
lines of `fails`, a function's `decreases`, a refinement and its error) is
walked, then each `while` and `loop` outside a predicate: `BONE-CONTRACT-006`
when it can repeat, has no measure and its function's row lacks `diverge`,
then its invariants and measure. The walks report impure calls and calls of
functions with an `inout` parameter, `try`, statements a predicate may not
hold, `result` and `old` where they mean nothing, `old` of a name the
contract binds (`BONE-CONTRACT-002`, `-003`), and the limit of 256 nested
expressions (`BONE-CONTRACT-004`). The arms, quantifiers and loops are
gathered by a walk of every body and ordered as the C parser numbers them,
by where they end. The type checker records for each loop whether its body
can run again (`reachable_backedge`), and the effect checker the row each
call of an effect-polymorphic function performs. `BONE-CONTRACT-001` and
`-004` of this phase cannot be reached through the C compiler: the type
checker reports a predicate that is not Bool, and the parser and the type
checker the depth, first.

`compiler_checks` compares, on each of the 982 units of the corpus whose
effects check, the contract errors with those of `bone check`, in order:
971 of 971 units the C compiler accepts are accepted alike, and 11 of 11
units it rejects are rejected alike; the effect errors of the 991 units
whose types check, guards and quantifiers included, agree too. The corpus
had only a few of these errors, so `tests/programs/contracts_rejected`
holds the rest: impure, `inout` and polymorphic calls in contracts and
refinements, statements in contract blocks, loops that need a measure in
functions, operations, methods, lambdas (one written in a contract
included) and tests, invariants and measures, guards and quantifier bodies,
predicates nested in predicates and in lambdas, and the block of
`let … else`. The comparison of the types still holds
(3720 of 3720 units accepted alike, 2553 of 2553 rejected alike, 162185
expressions and 16909 locals). With a Release build on macOS x86-64,
checking this package with its effects and contracts takes 1.09 s in
WebAssembly, against 1.06 s for the effects alone before stage 4a (best
of six runs on a loaded machine).

Stage 4b ports what IR lowering reports to users; the C compiler numbers
expressions as its parser makes them, each after those inside it, so
`lowering.bone` walks every body in that order. Dropped values are all
reported, then the first call that takes by `inout` what is not a local
place ends the phase; a `borrow` argument or receiver may be any value, and
the call takes its place only when it is one that is not an element of a list
or map, which is copied. `ownership.bone` follows `src/ownership.c`:
a value is move-only when its type holds a capability or it is an
operation bound to one; moves are tracked per body, the places a call
takes per call, loops are walked again until the moved locals settle, and
the first error ends the phase. `recursion.bone` builds the call graph of
`src/ir_recursion.c` over every callable, the prelude's included, in the C
order, each lambda a node of its own after the declaration that contains
it: direct calls, function values (a call through a name known to hold a
lambda, and a lambda passed as an open callback, reach that lambda, and a
lambda whose row is the effect-row parameter is reached where it is
created; any other call through one that is not an open callback reaches
every function named as a value, every operation taken as a value and
every lambda whose type matches the value's, with type parameters, `Self`
and `Never` matching any type and rows not compared; a name a lambda
captures counts as the `let` it copies), the predicate of each refined
type, a node after the callables reached from every construction and
record update of the type and from an entry point whose arguments can hold
it, capability operations taken as values, with the type their declaration
gives them, and through interfaces, methods through their implementation, through `Self` in a
trait's clauses or through a type parameter (every implementation a call or
a generic call's type argument selects, for which the type checker now
records the type arguments of generic calls). It numbers the components as
Tarjan's algorithm does, reports a cycle of lambdas alone at the function
that contains them and a cycle through a predicate at its type, and for a cycle of functions without measures, or one
a contract calls into, computes the helper summaries and searches for an
input of each member that every call passes a part of, as the C check
does; a cycle through a lambda never passes one. Neither has a limit on the depth of
an expression or a type, the number of a helper's inputs, or the length of
a chain of calls; the search may take exponential time, so both stop it
after 100000 steps and report that the compiler's limit was reached
(`BONE-CONTRACT-007`). The
bookkeeping that only the
C interpreter read (the use of each local, as copy, move, borrow or update)
is not ported; the lambdas each lambda on a cycle may be entered on top of
at run time, which `src/ir_recursion.c` stores in the IR,
are computed by `recursion_of` for the IR of stage 1b.

`compiler_checks` compares, on each of the 1055 units of the corpus whose
contracts check, the errors of IR lowering with those of `bone check`, in
order: 989 of 989 units the C compiler accepts are accepted alike, and 66
of 66 units it rejects are rejected alike, 28 of them for recursion. The
corpus had few of these errors, so `tests/programs/ownership_rejected`
holds 19 programs with dropped values and each ownership error,
`tests/programs/recursion_graph_rejected` 9 with recursion through
separate cycles, contracts, methods, function values, lambdas, names known
to hold a lambda, trait clauses and helpers, and a cycle whose search
reaches the limit, `tests/programs/recursion_lambda_nodes_rejected` 7
with cycles of lambdas alone, a lambda an open callback may hold, and
capability operations taken as values, and
`tests/programs/recursion_predicate_rejected` 5 with cycles through
predicates: through a function, a lambda, a record update, its own type and
two types. The other comparisons still hold
(3979 of 3979 units accepted alike, 2639 of 2639 rejected alike, 185071
expressions and 19852 locals in 470 packages). With a Release build on macOS x86-64, checking this package
with `--ownership` takes 1.54 s in WebAssembly, against 1.30 s with
`--effects` (contracts included); `compiler_checks` takes 46 s.

Stage 1b of the back end (`docs/design/bone-wasm-backend.md`) builds the
typed IR in Bone. `ir.bone` declares it as trees of enums and records over
interned types, with each callable's locals, body, contracts, obligations,
snapshots and writes; `lower.bone` builds its tables and types from the
checked program and `lower_body.bone` lowers bodies and contracts as
`src/ir.c` does, `is` tests as matches, a statement `if` with a synthetic
`else`, `length(old(e))` as a snapshot read; `recursion.bone` gives it the
cycles and the lambdas a lambda may be entered on top of, and the writes
analysis follows `src/ir_writes.c`. `description.bone` encodes the program
description of `src/program_description.c` from it. `--ir` prints the IR as
text, `--ir-all` with the prelude's callables, and `bone inspect --ir`
prints the C IR the same way (`src/ir_text.c`): positions as
`file:offset`, entities by name and position instead of index, types
structurally, a cycle by its least member, effects and writes sorted and
the records in sorted order, so the two can be compared as text.
`compiler_checks` finds the IR alike on 989 of 989 units of the corpus that
check (515 files, 474 packages) and with the prelude's on
`tests/programs/arith_add`, and, with `--module`, the description alike
byte for byte apart from the frame sizes on 945 of 945 units that build.
The comparison found one C bug, fixed in `src/parser.c`: the span of a
declaration without a body ran on over the comments after it. Not ported:
the use of each local (`local_use`) and its validator,
`bone_ir_callable_matches_requirement`, the validated-IR layer, the hooks
of the interpreter, and the guards in `src/ir.c` of what the checks already
guarantee. With a Release build on macOS x86-64 and the module built with
`-O`, checking this package with `--ownership` takes 1.99 s in
WebAssembly, building its IR as well 2.29 s, and printing the IR (141 000
lines) 2.53 s (best of five on a loaded machine).

Stages 2 and 2.5 of the back end compile programs without aggregates to
WebAssembly. `wasm_encode.bone` (`wasm_encode`) writes the binary format
and knows nothing of Bone: LEB128 numbers, one function for each
instruction, appending to a `Code` (the bytes, and the call targets, each a
padded five-byte LEB128 number fixed when the `Module` is encoded, so that
a call can name a function before the imports are all known), and
`encode`, which writes the sections in order and the custom section `bone`
last. `wasm_emit.bone`, `wasm_emit_runtime.bone`, `wasm_emit_data.bone` and
`wasm_emit_body.bone` (`wasm`) are the emitter, ported construct by construct from
`src/wasm_emit*.c` and writing the same module interface
(`docs/wasm-backend.md`): `build_module` takes the IR and returns the
module's bytes, the reason `bone build` gives for a program it rejects, or
the constructs not supported yet with their spans. It never stops at the
first: an unsupported construct is recorded and becomes `unreachable`.
Every value is an `Int64`, a `Bool`, `()`, a `Text`, a capability or a
distinct or refined type over one of them, held in one i64. Texts and
capabilities are counted objects with C's layout, allocator and reference
counts (`bone:release` with the dead stack and the walk of shapes,
`wasm_emit_data.bone`): every expression yields a reference its consumer
owns, operands that are only looked at are borrowed, and locals, held
temporaries and snapshots are released when their scope, a `break` or the
function ends, as `src/wasm_emit_body.c` does. Text literals are static data; `+`, `+=` (in place when the local
holds the text alone), `==`, the ordering operators, text patterns,
`length`, `byte_length`, `to_text` on an `Int64`, `is_boundary`,
`matches_at` and `slice` are C's routines, and a `Text` entry argument is
the host's. A capability operation goes through its dispatch unit: the
host's import (`Console.write`, `ErrorConsole.write`, `Configuration.read`)
with the receiver's handle and the call's span in the failure globals, the
implementing capability's operation for an interface, or the operation's
body; a capability built in the program (`Logger { sink = console }`) is
`[definition][source]`. An operation that can fail or mints a capability
is not supported yet. A unit of the module is a callable's body, for
type arguments and trait methods when it is generic, or the check of a
refined type's predicate; the worklist writes each once. Checked
arithmetic and the failures and call-depth check are runtime routines, as
in C. `requires`, `ensures` with `old`, loop invariants and measures,
recursion measures with the per-cycle globals, refined values made in a
body and refined entry arguments are checked at run time as the C back end
checks them. Two choices differ from the C back end: a refined type's
predicate is compiled once, as a function that returns 0 when every line
holds and otherwise one more than the position of the first line that does
not, where C compiles it into each construction (written in Bone, a
predicate inlined into the expression walk would recurse on a node that is
not a part of the one being walked); and the frame budget counts two
frames per level of call depth when a predicate check exists, as that
check runs in a Wasm frame of its own without a level of its own. Stage 3 adds aggregates and memory, ported from the same files.
`wasm_emit_moves.bone` finds last uses as `src/wasm_emit_moves.c` does: a
read of a local on its last use takes the local's reference, and a plain
function owns the parameters its body moves on, so `state = step(state)`
updates in place. The C back end knows a read by its expression's index;
this IR is a tree without indices, so a read is known by its local and its
span (two reads of one local cannot share a span; if the IR ever held two,
neither would move), which keeps the IR and its comparison with C as they
were. `shape` (wasm_emit.bone) gives each type C's shape; records, enum
values (the prelude's `Option` and `Result` among them, payload-free ones
as shared static objects), tuples, lists, maps and bytes are built, read
and written through places with `own` on each object of the path, matched
in `match`, `let` and `is`, iterated by `for` and the quantifiers, and
passed as entry arguments, whose refined values are checked as C checks
them (`wasm_emit_values.bone`, `wasm_emit_body.bone`).
`wasm_emit_collections.bone` holds C's routines of memory (`copy`, `own`,
the walk stack), of messages built at run time, and of text, bytes and
lists; `wasm_emit_types.bone` the helpers of each type: equality, hashing
that agrees with it, the walks over recursive types on the walk stack, the
six helpers of each map type and the checks of entry arguments. A record
update retains the fields of the record under any distinct or refined type
around it, typed by that record's own type arguments; C took them in the
outer type's environment and so refused a generic record inside a
non-generic distinct or refined type, now fixed in `src/wasm_emit_body.c`
(`tests/programs/record_update_generic_wrapped`). The stress programs of
`tests/stress/memory/` and
`examples/lexer`, built by each back end without `-O`, print the same and
take the same time and memory within 0.6 MB (macOS x86-64, median of three:
`text_churn` 1.64 s / 9.7 MB against 1.63 s / 9.6 MB, `deep_chain` 0.35 s
/ 15.2 MB against 0.36 s, `lexer` 0.63 s / 25.4 MB against 0.64 s /
26.0 MB), and every `memory_*` case that builds agrees with C within its
`--max-memory`. Without
Binaryen there is no `-O`. `wasm_build.bone` is `--build`: it loads,
resolves, checks and lowers each path and writes the module to the
directory `out`, which every run of the compiler is now granted.

Stage 4 adds failure, `inout`, function values and the explanation of false
tests, ported from the same files. `wasm_emit_failure.bone` holds the
pending failure and its globals, error tags, `fail`, `try` with and without
`recover` arms, the test after each call that can fail, the `fails` lines
and the failure exit of a body, host operations that can fail or return a
new capability, and the rendering of an unhandled error through
`bone:unhandled`, the `bone:render:<type>` helpers and `bone:render_walk`.
`wasm_emit_inout.bone` passes `inout` arguments and receivers in cells,
checks a call's failure before writing them back in parameter order, and
binds and returns `inout` inputs in the callee; a whole local passed `inout`
to a call that cannot fail gives up its reference, so the callee updates in
place. `wasm_emit_functions.bone` writes function values as C does
(`[table index][receiver]`, a named function's as a shared static object, a
lambda's with its environment of captured values), the function table and
its entries, `call_indirect`, and the cycle checks of lambdas.
`wasm_emit_tests.bone` and `--build-tests` build a module of tests: one
export `test:N` per test of the package, in order, and, when a test is
false, the exported global `bone_test_explanation` holding a `Text`: the
file offset, line and column of the first false conjunct, its source on one
line, and for a comparison its operator and both operands rendered (design,
section 8). The location and source are static text; only the operands are
rendered at run time. Choices that differ from C, none observable: the
failure exit of a body encloses the guarded exit, the reverse of C; a
refined type's error raised under `try` is a function of its own per type,
as its predicate is; render helpers are written whenever requested; error
tags are numbered by this back end's type table; the function table is
written only when it has entries; and C writes a module of tests without a
`bone` section, where this one carries the description without an entry.

Until stage 6, `tests/programs/run.py --builder` (CTest `programs_builder`,
in a Wasm build) built each program of the corpus once with the compiler module
(about 66 programs to a launch, the launches in parallel) and once with
`bone build`, then compares: the `bone` sections byte for byte apart from
the frame size, and every `run` run of the program on both modules (exit
status, stdout, stderr and the files it writes). A program the Bone
compiler rejects must not build with `bone build` either.
`tests/programs/bone-backend-unsupported.txt` lists the cases it cannot
build yet; a listed case must be reported unsupported, and one that builds
fails the run until it is removed. With `--node` (CTest passes it when Node
is found) the programs of `test` runs are also built with `--build-tests`,
each test is called under Node (`tests/programs/test_explanation.mjs`), and
its status and explanation must match what `bone test` reports. Of 543 cases, all 543 agree (484 built and run alike, 59
rejected by both) and the list is empty (before stage 4: 367 agreed and 158
were listed; before stage 3: 196 and 329; before stage 2.5: 74 and 451).
`programs_js_host_builder`, `lexer_example_builder` and
`json_example_builder` run the JavaScript host's corpus runs and the large
examples on modules this back end built; all pass. Built by each back end
without `-O`, the stress programs and `examples/lexer` print the same and
take the same time and memory within 0.4 MB (macOS x86-64, median of three,
stage 4: `text_churn` 1.22 s / 10.1 MB against 1.23 s / 10.2 MB for C,
`deep_chain` 0.25 s / 16.1 MB against 0.24 s / 16.2 MB, `lexer` 0.45 s /
27.2 MB against 0.45 s / 27.5 MB; the other five take under 0.03 s and
within 0.2 MB). With a Release build on macOS x86-64 and the module built
with `-O` (2.37 MB, against 2.2 MB before stage 4), building one program
takes about 1 s against 0.03 s for `bone build`, almost all of it loading
the compiler module and checking the prelude. The whole `programs_builder`
run takes about 50 s with 8 workers on a loaded machine.

Stage 5 measures this package built by itself against the module the C back
end builds, before the C back end is deleted
(`scripts/measure-self-build.py`, which built each stage once; deleted with
the C back end at stage 6). Stage 1 is
the package built by `bone build`, with `-O` (2.42 MB) and without
(2.80 MB); stage 2 is the package built by running stage 1 with `--build
compiler` (2.78 MB); stage 3 is the package built by running stage 2. Stage
2 equals stage 3 byte for byte, and stage 1 with and without `-O` build the
same stage 2. Until stage 5 the back end could not build this package: it
looked for the prelude's `Option` among the IR's last declarations, which
are the program's lambdas when it has any, so a program with a lambda that
called `to_int` on a text failed (`tests/programs/text_to_int_beside_lambda`);
it now finds the prelude's declarations by their spans. Run in place of the
`compiler_module` fixture, stage 2 passes `compiler_front_end`,
`compiler_checks` and `programs_builder` (540 of 540 cases); the last two
take 117 s and 38 s with 6 workers, against 109 s and 37 s with stage 1
`-O`, which takes 29 s more to build.

With a Release build on macOS x86-64 (16 cores, shared with other work: load
average 4 to 35 over the run), median of three, the compared runs
interleaved; processor time counts Wasmtime's compiling threads:

| Building | `bone build -O` | `bone build` | stage 1 `-O` | stage 1 | stage 2 |
| --- | --- | --- | --- | --- | --- |
| nothing (the module compiled by Wasmtime) | | | 0.92 s / 682 MB | 0.43 s / 211 MB | 0.40 s / 214 MB |
| `compiler/` | 29.4 s / 802 MB | 0.53 s / 186 MB | 4.64 s / 762 MB | 5.25 s / 336 MB | 5.05 s / 327 MB |
| `tests/programs/text_to_int` | 0.07 s / 12 MB | 0.04 s / 9 MB | 0.97 s / 698 MB | 0.45 s / 224 MB | 0.44 s / 216 MB |
| `examples/lexer` (with `compiler/`) | 0.56 s / 124 MB | 0.26 s / 114 MB | 3.70 s / 752 MB | 4.06 s / 325 MB | 3.96 s / 323 MB |

Stage 2 is as fast as stage 1 without `-O`, as its code is the same but for
small choices. Wasmtime compiling the compiler module takes 0.40 s, but 5.4 s
of processor time spread over the cores, and 214 MB; this is 91% of building
a typical program, whose prelude checking and back end take 0.03 s together.
Stage 2 building `compiler/` (5.09 s in that run), by phase, from a copy of the package
that stops after each: compiling the module 0.39 s (8%), loading and parsing
0.44 s (9%), resolving 0.11 s (2%), types 1.51 s (30%), effects and contracts
0.12 s (2%), the checks of lowering, ownership and recursion 0.66 s (13%),
building the IR 0.52 s (10%), the back end 1.31 s (26%) and writing 0.03 s. A
profile of stage 1 without `-O` (the same code, with names) under Node,
whose shares only approximate Wasmtime's, puts two thirds of the time in the runtime's routines of memory: releasing 28% (of
which the walk of an object's counted slots, `bone:children`, 22%), allocating
9%, retaining 7%, appending to lists 5%, finding and inserting in maps 7%.
The biggest cuts, in order: (1) keep Wasmtime's compilation of the compiler
(design, section 8), which leaves a typical build at about 0.04 s, as fast as
`bone build`, and removes 5.4 s of processor time from each launch, which a
machine with two cores pays as about 2.7 s; (2) cheaper reference counting in
the emitter's runtime, which every program shares: the count's test inline
before calling `bone:release`, and a release for each shape rather than
`bone:children` reading the shape at run time; (3) `has_capability` in the
type checker, which walks a type's fields again for each query, 7% of
building `compiler/` and 12% of `examples/lexer`, and could be remembered per
type.

Programs built by each back end, run on the inputs of
`tests/stress/memory/run.py`, plus a recursive Fibonacci of 35 and 300 million
checked remainders in a loop; each back end's output is the same:

| Program | C `-O` | C | Bone |
| --- | --- | --- | --- |
| `text_churn` | 1.15 s / 9.6 MB | 1.21 s / 10.1 MB | 1.21 s / 10.2 MB |
| `deep_chain` | 0.23 s / 15.2 MB | 0.24 s / 16.3 MB | 0.24 s / 16.1 MB |
| `examples/lexer`, 4 MB | 0.27 s / 27.0 MB | 0.45 s / 27.3 MB | 0.45 s / 27.1 MB |
| Fibonacci of 35 | 0.16 s / 8.9 MB | 0.36 s / 9.7 MB | 0.34 s / 9.7 MB |
| 300 million remainders | 1.19 s / 9.0 MB | 5.54 s / 9.8 MB | 5.52 s / 9.8 MB |

The other five stress programs take 0.01 to 0.03 s and 11 to 16 MB with each.
What giving up `-O` costs: the Bone back end matches the C one without `-O`;
against `-O`, programs of checked arithmetic and calls run 2.1 (Fibonacci)
to 4.6 times (remainders) slower, the lexer 1.7 times, and programs that
spend their time in the runtime's text and memory routines 4 to 5% slower.
The compiler itself loses little: its work runs 1.25 times slower without
`-O` (4.65 s against 3.72 s after compiling the module), but the optimized
module, whose inlined functions are large, takes Wasmtime 0.92 s and 682 MB
to compile against 0.40 s and 214 MB, so stage 2 builds `compiler/` only 9%
slower than stage 1 `-O`, builds a typical program twice as fast, and needs
less than half the memory. Building stage 1 `-O` itself takes Binaryen 29 s
and 100 s of processor time, against 0.53 s without.

Stage 6 is the bootstrap (design, sections 7 to 9). `seed/compiler.wasm`
is a module of this package, committed with `seed/source.sha256`, the
digest of the sources it was built from (`scripts/source-digest.sh`: this
package's `.bone` files and `bone.package` and `prelude/prelude.bone`). The
first seed was stage 2 above. A Wasm build makes `bone_bootstrap`, a `bone`
without a compiler module, which runs the seed with `--build compiler` to
build A; A builds B; `bone_serialize_compiler` writes Wasmtime's
compilation of B; and `bone` embeds both, compiling B only when the engine
refuses that compilation. `bone check`, `bone build`, `bone run` and
`bone test` run B on the C host, which no longer runs the C front
end first (stage 2 of `docs/design/retire-c-front-end.md`), and so does
`bone fmt` (stage 3): the sources
from `/`, as `--shown` names them, with the paths of packages resolved by
the host, the prelude and the output from in-memory roots. B reports the diagnostics (`--check`, or `@@ path errors
N` from `--build`), the application errors `bone run` reports for a
program without an entry point (`BONE-RUN-001`) and for an entry point
that takes a capability the host does not supply (`BONE-RUN-003`) as `@@
path application 2`, and with `--build-tests` the list of tests (`@@ path
tests N`: the offset of each test's definition, its file and its label).
A module names its files by the shown paths with `.` and the components
`..` cancels left out; `--prefix=P` still names them by P followed by
their path below the directory the compiler reads, as the seed's
`--build compiler` does. `bone test` reports the explanation the
module of tests leaves in `bone_test_explanation`. The C front end's
check is kept, hidden, as `bone inspect --diagnostics`, from which
`tests/record_verdicts.py` records its verdicts while C exists. The C back end, Binaryen and `-O` are
gone. `scripts/update-seed.sh` updates the seed: the current seed builds A,
A builds B, B builds C, B must equal C, and B becomes the seed, in a commit
of its own.

The checks: `bootstrap_fixed_point` (`bone build compiler`, which is B
building C, and B = C, 5 s) and `bootstrap_seed` (A = seed when the digest
matches, skipped otherwise) are in the fast suite of a Wasm build. The
corpus runs with B: `programs_wasm` builds each program once with `bone
build` and checks every run, `test` runs with `bone test` included,
against the expected outputs. `programs_js_host`, `lexer_example` and `json_example` run
modules B builds. `compiler_front_end` and `compiler_checks` run B, about
250 units to a run, with the runs in parallel, and compare with the C
compiler's recorded verdicts; one `--types` run serves both the resolver's
and the type checker's comparison, since it prints the resolver's verdict
first. `compiler_ir` compares B's IR with `bone inspect --ir`.

The seed is 2.79 MB (1.06 MB under gzip -9); Wasmtime's compilation of B is
5.8 MB, and `bone` (Release) 9.7 MB. A Debug Wasm build from scratch takes
13 s with 6 jobs, of which A and B take about 5 s each, against 2.3 s
before stage 6 (which then built the `compiler_module` fixture, 34 s with
Binaryen's `-O`, when the tests ran). With a Release build on macOS x86-64,
median of five, `bone build` takes 0.03 s and 24 MB for
`tests/programs/text_to_int` (stage 5 predicted 0.04 s; running stage 2 took
0.44 s and 216 MB), 2.7 s for `examples/lexer` (3.96 s) and 3.6 s for
`compiler/` (5.05 s).

## Notes on writing it in Bone

- Keywords cannot name a variant, a field, a parameter or a local, so the
  token kinds end in `_` (`Kind.if_`), and the tree says `recovery`,
  `declared`, `invariants`, `effect_row` where `recover`, `function`,
  `invariant`, `effects` would read best.
- Every recursive function needs a measure. The functions of the expression
  parser call one another through a cycle that each token can enter again,
  so each takes a depth `d`, passes `d + 1` to every call in the cycle, and
  declares `decreases { deepest() - d }`. A `diverge` effect would be the
  alternative, and would spread to every caller. The tree walk in
  `format.bone` recurses on parts of its argument and needs no measure.
- The parser does not fail, so it needs no `try`; an abandoned parse reads
  as the end of the file, and loops test `p.abandoned` so that their measure
  decreases.
- A binding test, `if e is some(x) { … }`, or `let some(x) = e else { … }`
  where the other case leaves the function, takes an option apart.
- Bytes are compared with character literals, `source[at] == '"'`, and
  classes of them with closed ranges, `'a' ..= 'z'`; the UTF-8 table is
  written in hexadecimal, as the Unicode standard writes it.
- The formatter keeps one `List<Bool>` per fact where the C formatter keeps
  one byte of flags per token.
- The value of an `if` used as a statement must be `()`, so a call made for
  its effect on an `inout` parser whose result is not needed is written
  `let _ = advance(inout p)` when it ends such a block.
- A recursive function without a measure must pass a part of one chosen
  parameter on each call of its cycle, and a strict part on some call of
  every cycle (specification, Recursion). The resolver walks expressions,
  conditions, lambdas and loop clauses; where two of these called one
  another with the same value, they are merged into one function
  (`expression` takes a flag that says whether a condition keeps its
  bindings) or take the whole record (`loop_clauses`). The type checker's
  cycle through expressions, blocks and statements needs no measure either:
  a function that would recurse on two parts of a node (`match_type`,
  `try_type`, `binding_effect`) takes the node and binds its parts with
  `let … else` or a `match`; a block is checked through `block_expected`,
  not as a new `Expr.block`; a lambda's body is taken from its node, not
  from the checker's tables; the elements of a map are visited in place
  rather than gathered in a list; and `&&` and `is` are checked on the tree
  itself: the C parser makes a test that binds names take the conjuncts
  after it into its first arm, so that test, and each `&&` on the way to it,
  stays open in a list until the conjunction ends.
- A call may not read a field of a value it also takes `inout`, so the
  resolver binds `r.top` and the like to a `let` before such a call.
- The C compiler numbers a lambda's item right after the declaration it is
  written in, while the resolver numbers lambdas after every other
  declaration; the effect checker walks declarations in the C order, since
  that order decides the components of the call graph, the order of the
  atoms of inferred rows, and the order of the errors.
- The syntax tree keeps no argument for `pure` and `panic` in an effect row,
  so the checkers read it from between the angle brackets.
- The type checker keys what it learns of an expression by its file and
  its span (`c_span`). An expression in parentheses takes their span, the
  outermost pair's (specification, Diagnostics), while the tree keeps the
  parentheses as a node of their own; so the parser records, in the
  file's `parentheses`, the span of each expression written in them, and
  an expression and the parentheses around it share one key, as they are
  one expression to the C compiler.
- Bindings cannot be named like a variant of the type matched on, so a
  pattern over `Ty` binds `failure` where `error` would read best.
