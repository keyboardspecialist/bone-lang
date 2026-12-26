# The compiler

Bone's compiler, written in Bone: it reads a program, checks it, formats it,
compares and merges contracts, and writes WebAssembly. The build bootstraps
it from `seed/compiler.wasm`, and `bone` embeds the result; the C in `src/`
is only the host that runs it. What it accepts and reports is given by
[the specification](../docs/specification.typ).

`bone.package` confines the host's capabilities to the modules that load
programs, print reports and write modules: the lexer, the parser, the
resolver, the type checker and the back end can hold none of them.
`bone contracts --authority compiler ReadDirectory` lists the modules that
read files, and `Directory` those that write them.

## Modules

A program goes through these in order. A phase that reports errors stops
the ones after it.

- **Lexing and parsing.** `lexer.bone` gives the tokens and every error of
  the lexer; `parser.bone` and `parse_*.bone` build the tree of
  `syntax.bone` or fail with all of a file's errors. The parser records an
  error in its state and goes on: where it gives up on a type, a pattern or
  a declaration's header, it marks the parse abandoned, which makes the next
  token read as the end of the file, so that the functions in between return
  placeholders (`Expr.error`, `Pattern.error`, `Type.error`) without
  reporting more, until the function that recovers clears the mark.
- **Loading.** `load.bone` reads a lone file, or a package directory with
  its modules and the path dependencies its `bone.package` names, and the
  prelude, and parses each file. It keeps each manifest's `confine` and
  `deny` lines. It finds and reads each package's files through a
  `ReadDirectory` of that package's directory, made with `subdirectory`;
  only `gather` and `add_dependencies`, which read manifests and resolve
  dependencies, and `load_files`, which makes those, hold the whole one.
  `parsed` builds what was read; `report::check_sources` uses it to check
  source texts and a prelude text a test holds, reading nothing.
- **Resolution.** `resolver.bone` and `resolve_bodies.bone` find what each
  name means. `resolved.bone` is the result, flat lists that refer to one
  another by index: the declarations, the locals, and each name written in
  the source with what it names. Names are looked up innermost binding
  first, then the declarations of the module, the file's imports and the
  public prelude.
- **Types.** `types.bone` has the type of a value as the checker knows it.
  `typecheck.bone` checks declarations, written types, traits and
  implementations, contracts, bodies (callees first) and inferred errors.
  Beside it are `type_rules.bone` (written types, which types fit,
  traits, method lookup), `type_expressions.bone`, `type_calls.bone` (calls,
  constructions, error sets), `type_blocks.bone` (blocks, bindings, `match`,
  patterns, `try`, contracts), `type_patterns.bone` (exhaustiveness,
  unreachable arms and alternatives), `type_authority.bone` (the entry
  parameters each capability value may derive from) and `type_survey.bone`
  (the walk that finds lambdas, calls and names before bodies are checked).
  An expression whose type an error leaves unknown has the type `error`,
  which fits everywhere, so that one mistake is reported once.
- **Boundaries.** `type_boundaries.bone` resolves the manifests' `confine`
  and `deny` lines and reports what holds a capability where a line does not
  allow it, and gathers what the contract tools need of authority:
  `narrowing.bone` says which functions and operations narrow or mint a
  capability, by the declarations their types resolve to, and
  `authority_view.bone` prints it per capability for `bone contracts
  --authority`.
- **Effects and contracts.** `type_effects.bone` infers and checks the
  effect rows, component by component of the call graph.
  `type_contracts.bone` checks what a predicate may do and which loops need
  a measure; `type_vacuity.bone` rejects the conditions that say nothing
  and the narrowings and mintings that state nothing. `type_writes.bone` infers what each function writes of its
  `inout` parameters, callees first as rows are inferred, checks declared
  `writes` clauses and gives the contract tools the inferred sets.
- **Dropped values, ownership, recursion.** `lowering.bone` reports values
  dropped in statement position and `inout` arguments that are not places;
  `ownership.bone` tracks moves of capabilities and the places each call
  takes; `recursion.bone` builds the call graph and looks for a measure or
  an input that every call of a cycle passes a part of.
- **The IR.** `ir.bone` declares it, as trees over interned types;
  `lower.bone` and `lower_body.bone` build it from a program that checks and
  report nothing.
- **The back end.** `wasm_emit*.bone` write the module
  ([docs/wasm-backend.md](../docs/wasm-backend.md)), through
  `wasm_encode.bone`, which knows the binary format and nothing of Bone.
  `description.bone` encodes the program description a host reads.
  `wasm_emit_probes.bone` writes a module of probes instead, and
  `wasm_emit_read.bone` its readers of values. `wasm_emit_samples.bone`
  tests the emitters of values on an emitter as the back end builds one,
  which `--evidence` cannot generate.
- **Evidence.** `trials.bone` runs a function in a module of probes, on the
  calls the tests make and on generated inputs, against its contract or
  against the same function of another version, and shrinks the input to
  show. `evidence.bone` writes from that the lines of `bone contracts
  --evidence`, and `behavior.bone` the runs of `bone diff`: which functions a
  change reaches (`reach.bone`), whose types changed, and the lines and counts
  of the report. `mentions.bone` walks the IR for what code mentions, for both
  `reach.bone` and the generator. `probe_inputs.bone` generates the inputs,
  `probe_values.bone` has them as values and reads and writes them as text,
  and `probes.bone` says which functions can be run and what the end of a
  call means. A module of probes is a `probes::LimitedModule`, a host
  `ProbeModule` with the limits its calls may take, held by `tools`,
  `evidence` and `behavior`; `trials` and `probe_inputs` take a
  `probes::ProbeRunner`, which only runs probes, checks and tests, and the
  manifest confines both.

`run` in `main.bone` runs one mode, named by its first argument. The host
gives it the sources, the prelude and the output as directories, some of
them in memory:

- `--check`, `--format`, `--inspect`: `bone check`, `bone fmt` and `bone
  inspect` (`report.bone`, `format.bone`, `inspect.bone` with
  `type_inspection.bone`).
- `--build`, `--build-tests`: `bone build`, `bone run` and `bone test`
  (`wasm_build.bone`). The module of tests exports one function per test,
  which leaves its explanation in `bone_test_explanation` when it is false
  (`wasm_emit_tests.bone`).
- `--build-embedded`: `--build` for the module `bone` embeds, whose entry
  point takes a capability no other program is given. Only the build of
  `bone` uses it; `run` mints the `HostOnlyEntry` that lets `wasm_emit.bone`
  build such a module from its `Authority`, and the manifest confines both.
- `--build-probes`: the module of probes of every function and refined type
  that can be tried ([docs/wasm-backend.md](../docs/wasm-backend.md), Modules
  of probes), for `tests/probes/probes.py`, which looks at the module.
- `--probe`: runs functions on given inputs in such a module and prints what
  came of each (`tools.bone`, over `probes.bone`), for
  `tests/probes/probes.py`: no command of `bone` can be given an input, a
  text that is no value or other limits.
- `--show`, `--contracts`, `--diff`, `--patch`, `--merge`, `--merge-file`:
  the contract tools (`tools.bone`, over `declarations.bone`,
  `contract_view.bone`, `authority_view.bone`, `narrowing.bone`, `evidence.bone`,
  `contract_diff.bone`, `behavior.bone`,
  `patch.bone`, `merge.bone` and `digest.bone`).
- None: each file named is formatted, one report after another.

The compiler prints sections, each a line `@@ PATH KIND N` followed by what
it announces, which the host turns into output, files it writes all or none
and an exit status. A package is the directory its path resolves to,
after symbolic links, which a `ReadDirectory` does not tell: so the host
gives the resolved path of the root, and `run` takes a `PackagePaths`, which
`host.bone` declares, to resolve those of dependencies.
`--shown=P` names the files as the user wrote the path P.

There are two entry points
([docs/design/compiler-host.md](../docs/design/compiler-host.md)). The one of
`compiler/`, in `main.bone`, makes the compiler an ordinary program, which
`bone run` runs; its `PackagePaths` is `WrittenPaths`, written in Bone, which
resolves a path as text, and its `ProbeModules` is `NoProbeModules`, which runs
nothing. The one of `compiler/embedded/`, a package that depends on this one,
takes both from the host, which gives them to the module `bone` embeds and to no
other. A new parameter of `run` that the host
must supply is declared in `host.bone` and added to both.

`examples/lexer` uses the lexer as a dependency.

## Running and testing it

```sh
bone check compiler
bone check compiler/embedded
bone test compiler
bone build compiler -o build/compiler.wasm
bone run build/compiler.wasm --dir=source=. --dir=prelude=prelude --dir=out=build -- examples/json/main.bone
bone run build/compiler.wasm --dir=source=. --dir=prelude=prelude --dir=out=build -- --check examples/json
bone run build/compiler.wasm --dir=source=. --dir=prelude=prelude --dir=out=build -- --build tests/programs/cli_exit_42
bone run build/tests_programs_cli_exit_42.wasm
```

[tests/README.md](../tests/README.md) describes what holds the compiler to
the specification: the program corpus, the verdicts recorded before the
first compiler, in C, was deleted, the seed as a second opinion, and the
fuzzer.

## Bootstrapping

`seed/compiler.wasm` is a module of this package, committed with
`seed/source.sha256`, the digest of the sources it was built from
(`scripts/source-digest.sh`). The build makes `bone_bootstrap`, a `bone`
without a compiler, which runs the seed to build A from `compiler/`; A builds
E from `compiler/embedded/`; `bone_serialize_compiler` writes Wasmtime's
compilation of E; and `bone` embeds both, compiling E only when the engine
refuses that compilation. For the tests A also builds B from `compiler/`.
`bootstrap_fixed_point` checks that E builds B again, and `bootstrap_seed`
that A is the seed when the digest matches.

`scripts/update-seed.sh` makes B the seed, once B builds itself, in a commit
of its own. The sources of `compiler/` must build with the seed, so a new
feature of the language is used here only after a seed that has it.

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
  itself: a test that binds names takes the conjuncts after it into its
  first arm, so that test, and each `&&` on the way to it, stays open in a
  list until the conjunction ends.
- A call may not read a field of a value it also takes `inout`, so the
  resolver binds `r.top` and the like to a `let` before such a call.
- The resolver numbers lambdas after every other declaration, but the
  checkers walk each lambda right after the declaration it is written in:
  that order decides the components of the call graph and the order of the
  atoms of inferred rows.
- The syntax tree keeps no argument for `pure` and `panic` in an effect row,
  so the checkers read it from between the angle brackets.
- The type checker keys what it learns of an expression by its file and
  its span (`c_span`). An expression in parentheses takes their span, the
  outermost pair's (specification, Diagnostics), while the tree keeps the
  parentheses as a node of their own; so the parser records, in the
  file's `parentheses`, the span of each expression written in them, and
  an expression and the parentheses around it share one key, as they are
  one expression.
- Bindings cannot be named like a variant of the type matched on, so a
  pattern over `Ty` binds `failure` where `error` would read best.
