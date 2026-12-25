# Design: contracts that carry meaning

Status: decided by the owner on 2026-12-25: the specification text of
section 3 and every recommendation of section 5. Nothing here is built yet. It designs step 2 of the roadmap: "public functions state `ensures`
or say `ensures nothing`; an `inout` record's write set inferred, shown and
declared; vacuous contracts are errors", starting in `compiler/`, and says
what the v0.2 criterion "Public functions of `compiler/` state real
contracts, checked by `--evidence`" means. Section 3 gives the
specification text, word for word, with where it goes; section 5 the
questions; section 7 the stages.

## 1. The problem

The project's goal is that a reader works from a declaration's contract
instead of its body. A contract can fail that goal in three ways, and
`compiler/`, the largest Bone program, shows all three.

**Silence.** `bone contracts --stats compiler` today:

```text
contracts: source 2112932 bytes, view 165269 bytes (7.8%)
contracts: 413 public functions, 12 with requires, 8 with ensures, 0 with fails
contracts: no postcondition: authority_view::authority_view, behavior::behavior_of, ... (405 names)
```

The roadmap's "2 of 36" was measured on 2026-12-15; the compiler now has
413 public functions, and 405 of them return a value or take an `inout`
parameter and state no postcondition. Nothing in the view tells a reader
whether a function has no `ensures` because nothing useful can be said or
because nobody wrote one. The view is 7.8% of the source, but it says
little.

**The threaded context.** 175 of the 413 take an `inout` parameter: 95 an
`inout Code` (an instruction buffer), 89 an `inout Emitter` (the back
end's state, a record of 35 fields), some both. The signature says the
callee may change any of the 35 fields. In fact (a regex estimate over the
bodies, section 2.3) the median public function that takes an `Emitter`
changes 2 of them, and 61 of the 89 change at most 4. `global` changes
`globals` and `global_ids`; `static_text` changes `data` and `texts`. That
is the most useful fact about such a function and it is not stated
anywhere.

**Contracts that hold and say nothing.** I added `ensures { true }` to every
public function of a copy of `compiler/` and ran `bone contracts --evidence
--stats` on it (17 s): 271 functions "held". The specification already
names such conditions under `--stats` (@empty-contracts), but only there:
`bone check` accepts them, and `--evidence` counts them as held. An
evidence report that can be satisfied by `true` is not trustworthy.

Two smaller findings from the same run bear on "checked by `--evidence`":

- 102 functions stopped on a defect and 13 broke a callee's `requires` on
  inputs their signatures admit: 64 indexes out of range (the compiler's
  records refer to one another by index, and generated values are not
  well formed), 25 negative "bytes" (`wasm_encode::unsigned` documents
  "value is at least 0" and does not require it), 12 `slice` with a span
  whose start is past its end. These are holes in the stated contracts.
- `compiler/` has 12 tests, all on the lexer, the parser, the formatter and
  `percent`. Every other public function's evidence comes from generated
  inputs alone.

## 2. Measurements

All on this machine, at 7ea90bc4, with `build/bone`.

### 2.1 Time

| Command | Time |
| --- | --- |
| `bone check compiler` | 2.7 s |
| `bone test compiler` (12 tests) | 4.1 s |
| `bone contracts --stats compiler` | 2.6 s |
| `bone contracts --evidence --stats compiler` (17 functions run) | 4.4 s, 315 MiB peak |
| the same with `ensures { true }` on all 413 | 17.0 s |
| `--evidence` on the eight example contracts of section 4 | 5.7 s |

`--evidence` today: 17 functions with a contract: 8 held (4 without
`ensures`), 0 broken, 4 stopped on a defect (`least_variant`,
`read_arguments`, `with_part`, `distances`, each on ill-formed generated
records), 5 not run (they take a capability); 7 not called by a test; one
test's recording did not finish. Evidence is cheap: every public function
of `compiler/` can be run in well under a minute, so the time budget of the
v0.2 criterion is not the hard part.

### 2.2 The public functions, by what a contract could say

Classified by signature (a script over the contract view):

| Class | Count | What a meaningful contract says | `--evidence` |
| --- | --- | --- | --- |
| Instruction and number encoders (`inout Code`, `inout Bytes`): `i64_add`, `call`, `unsigned`, `name` | 77 in `wasm_encode` | which bytes were appended, that the rest is untouched (write set), that a number reads back | runs; random `Code` is fine |
| Back-end emitters (`inout Emitter`): `global`, `static_text`, `routine`, `define_runtime`, `emit_unit` | 89 (66 not also taking `Code`) | write set; the index returned is valid and maps back to its key | runs, but a random `Emitter` is ill formed |
| Pure transformers and queries: `substitute`, `distances`, `index_files`, `meaning` | 92 | shape facts: lengths kept, indexes in range, round trips, agreement with a second definition | runs; ill-formed index-linked inputs stop on defects |
| Renderers (return `Text` or `Bytes`): `hexadecimal`, `fingerprint`, `percent`, `json_string`, `delta` | 50 | length, alphabet, that it reads back (`to_int_base`), a bound on rounding | runs well |
| Constants (no parameters): `code_integer_overflow`, `probe_limits`, `few` | 41 | nothing beyond the value; `ensures nothing` | run once |
| Predicates (return `Bool`): `is_keyword`, `same_signature`, `assigns` | 25 | usually nothing: the body is the definition other contracts use | runs |
| Parsers that fail: `parse`, `format_source` | 5 | on success, what the result covers of the input | runs; random bytes rarely parse, so test calls matter |
| Tools (take a capability): `load`, `tool_main`, `evidence_of`, `check_program` | 27 | little about the result; exit status ranges | not run |
| Other `inout` (`Mentioned`, `Ir`, `TestCalls`, `Text`, a map) | 7 | write set and what was added | runs |

So about 95 functions (constants, definitional predicates, tools) have
little to say, and about 318 have something real to say.

By module: `wasm` 131, `wasm_encode` 82, `declarations` 26, `report` 16,
`probes` 15, `probe_inputs` 14, `types` 14, `contract_diff` 12, `lexer` 12,
and 23 modules with 1 to 9.

Statements today: 12 `requires`, 8 `ensures`, 0 `fails`; capabilities are
taken by 27.

### 2.3 Write sets

A regex fixpoint over the bodies of the 366 functions that take
`e: inout Emitter` (direct assignments to `e.f`, `inout e.f`, and calls
passing `inout e`), not the analysis of section 3.3, gives for the 89
public ones: median 2 fields written, 61 write at most 4, 26 write 5 to 14,
and `emit_unit` writes 30 of the 35. The fields most often written:
`globals` and `global_ids` (46 functions), `functions`, `function_types`,
`function_type_ids` (35), `routines` (26). No public function writes none.
The paired fields (`globals` with `global_ids`, `types` with `type_ids`)
are interning tables; a write set shows them, and a later refactoring could
group them.

The analysis of section 3.3, built in stage 3 (`compiler/type_writes.bone`),
agrees with the estimate. Counting the fields of `Emitter` that a set
writes into (a path `e.helpers.maps` counts as `helpers`), the 89 public
functions that take an `inout Emitter` write: 1 field (9 functions), 2
(36), 3 (2), 4 (14), 5 to 14 (25), 18, 20 and 30 (one each), so a median
of 2 and 61 at most 4; `emit_unit` writes 30 of the 35 fields, in 38 paths.
`global` writes `e.globals, e.global_ids` and `static_text` `e.data,
e.texts`. No public set is a whole parameter (`{ e }`), the risk stage 3
named: calls through function values and methods take no `Emitter`. The 95
public functions that take an `inout Code` write `c.bytes` (74) or
`c.bytes, c.calls` (21); the 5 that take an `inout Bytes` write it whole.
Of the 1,126 functions `--all` shows with an `inout` parameter and no
`writes` clause, none writes nothing.

### 2.4 Impact outside `compiler/`

`bone contracts --stats` over every package in `examples/`, `tests/programs`,
`tests/packages` and `tests/probes` (651 directories, 507 that check):

- 836 public functions, 31 with `ensures`; 644 named "no postcondition", of
  which 573 are entry points (`main` 299, `launch` 274) that return an exit
  status. Without entry points: 71 functions, 17 of them in 6 examples
  (`expense_policy` 1, `json` 5, `ledger` 3, `lexer` 2,
  `unit_price_recovery` 1, `word_count` 5).
- Tool fixtures (`tests/diff_cli`, `patch_cli`, `contracts_cli`,
  `merge_cli`, `test_cli`, `run_cli`, `inspection_cli`, `formatter_cli`):
  about 410 functions in 62 directories, with an unknown share of entry
  points. Their expected outputs quote source, line numbers and
  fingerprints, so each edit regenerates expected files.
- Conditions that say nothing: 5 reports in 4 packages:
  `cli_contract_failure` (`requires false`),
  `contract_ensures_stops_at_first_false` (`ensures false`), both on
  purpose, and three narrowings or mintings in `capability_fields` and
  `lambda_capabilities`.
- 9 expected files say "states no ensures" or "without ensures".
- The prelude: 54 public functions, 22 `ensures` lines, 27 intrinsics.
- The specification: 49 public functions without `ensures` in 17 of its 52
  listings, among them `can_withdraw` in the chapter "The language at a
  glance" and the prelude's text functions in @prelude.

### 2.5 The baseline of stage 0

The times the stages hold to their 10% budget (7.2, item 5), measured
at 3407cc6c on this machine (an Intel Core i9-9900K, 16 threads) with the
`build/bone` of a default (Debug) build, the best of three runs of
`/usr/bin/time -p`, wall clock:

| Command | Time |
| --- | --- |
| `bone check compiler` | 1.81 s |
| `bone test compiler` (12 tests; 13 with stage 0's) | 2.91 s (3.58 s) |
| Building `compiler/` from the seed, `bone run seed/compiler.wasm --dir=source=. --dir=prelude=prelude --dir=out=OUT -- --build compiler` | 5.25 s |
| `bone contracts --evidence --stats compiler` | 4.36 s |

`report::check_sources` checks a program given as source texts with a
prelude text and reads nothing. Its test (`compiler/tests.bone`) checks a
20-line program twice, once accepted and lowered and once rejected, with a
prelude of 13 lines that holds only what the program uses: the whole
prelude, 26 KB, is not needed. The test takes between 10,000,000 and
20,000,000 steps under `bone test` and fits in 16 MiB, but its recording
does not finish within the limits of @diff-inputs (160,000,000 steps,
256 MiB): `--evidence` says `recording the calls of 2 tests did not
finish`, one more than before. Recording renders the arguments of every
call, and the arguments of the checker's functions are its whole state. So
until recording is cheaper, the back half of the pipeline gets its evidence
from generated inputs and `requires`, as the risk of stage 0 foresaw.

## 3. The design

Three parts, then the codes and what else is needed. Each part gives the
rule, then the specification text to insert.
Questions are in section 5; the text below assumes every recommendation.

### 3.1 `ensures nothing`

A public function that returns a value or takes an `inout` parameter
states what it guarantees, or says that it guarantees nothing more than its
types. `ensures nothing` is a clause, shown in the view and compared by
`bone diff`, so silence becomes a statement a reviewer can see and
question. It is checked as other clauses are (it holds trivially), and a
function with it is run by `--evidence` like any function with a clause:
running finds the defects its `requires` lets in.

Which functions must state one is the rule `--stats` uses today for "no
postcondition", without the entry point (question 2): a public top-level
function whose result type is not `()`, or that has an `inout` parameter. A
missing clause is `BONE-CONTRACT-008`. An empty block `ensures { }` would
satisfy the rule with nothing, so an empty `requires` or `ensures` block is
`BONE-PARSE-017`, as an empty `fails` block already is.

**Spec 3.1.1, Contracts, "Preconditions and postconditions".** The section
gets the label `<preconditions>`, which the codes below cite. After "One
block per clause gives `bone contracts` and `bone diff` one place to read
each kind of condition. Decided by the owner on 2026-12-15.", insert:

> A block holds at least one condition (`BONE-PARSE-017`). Instead of a
> block, `ensures nothing` says that the function guarantees nothing beyond
> its types, its effects and its write set (@write-sets): it is a clause
> with no condition, shown by `bone contracts` and compared by `bone diff`
> like any other, and `nothing` has this meaning only directly after
> `ensures`. A public top-level function MUST have an `ensures` clause, a
> block or `ensures nothing`, when its result type is not `()` or it has an
> `inout` parameter, unless it is the entry point (@entry), whose result is
> the exit status: a missing clause is `BONE-CONTRACT-008`, at the
> function's name, with the message `public function f states no ensures:
> write ensures { … } or ensures nothing`. Any other declaration may state
> `ensures nothing`, and need not state an `ensures` clause. So a reader
> of the contract view knows, for every public function, whether it
> promises something about its result, and a function that promises
> nothing says so where a reviewer sees it.

**Spec 3.1.2, @evidence-status.** Replace "Above each function that states
a `requires`, `ensures` or `fails` clause it prints one line" with:

> Above each function that states a `requires`, `ensures` or `fails`
> clause, `ensures nothing` among them, it prints one line

and replace "when the function states no `ensures`, the line says so,
because then it says only that the function did not stop." with:

> when the function states no `ensures` condition, the line says so, `(it
> ensures nothing)` or `(it states no ensures)`, because then it says only
> that the function did not stop.

**Spec 3.1.3, @bone-contracts.** Replace "and how many public functions
state a postcondition or a `fails` block" with:

> how many public functions state a postcondition, how many `ensures
> nothing`, how many state a `fails` block and how many a `writes` clause

and in the `--evidence` paragraph replace "and how many of those state no
`ensures`" with "and how many of those state no `ensures` condition".

**Spec 3.1.4, @bone-diff.** After the table of contract changes, insert:

> `ensures nothing` is an `ensures` clause with no condition: replacing it
> with a block adds the block's conditions, and replacing a block with it
> removes them. Adding or removing `ensures nothing` alone changes no
> condition and is reported as the facet line `ensures nothing added` or
> `ensures nothing removed`, which classifies nothing.

**Spec 3.1.5, Grammar.** Replace the `contract` rule's line `| "ensures"
"{" condition* "}"` with `| "ensures" ("{" condition+ "}" | "nothing")`,
`"requires" "{" condition* "}"` with `"requires" "{" condition+ "}"`, and
add `nothing` to the contextual words of the Notes: "`nothing` is a
contextual word: it is read as written above only directly after
`ensures`."

### 3.2 Contracts that say nothing are errors

The rules of @empty-contracts are syntactic and "decide nothing they cannot
be sure of", which is what an error needs. They move from `--stats` to
`bone check`, in the contracts phase, for the conditions of every
declaration (question 9), and gain two rules: an `ensures` condition that
does not mention the outcome, and a condition its types already decide.

**Spec 3.2.1, new section in Contracts, after "Contract purity"**, labeled
`<vacuity>`:

> == Conditions that say nothing <vacuity>
>
> A condition that holds on every call says nothing, and one that holds on
> none makes its function impossible to call or to return from. The
> compiler rejects the conditions it can be sure are one or the other, by
> the rules below, with `BONE-CONTRACT-009` at the condition; the message
> names the rule, as in `requires 1 + 1 == 2 says nothing: it mentions no
> parameter`. The rules are syntactic: a condition they do not recognize is
> accepted, and whether a condition that held on every input says more than
> its types is not decided (@evidence-status). They apply to the
> `requires` and `ensures` conditions of every function, capability
> operation, trait method and implementation method.
>
> - *Constant:* a `requires` condition in which no parameter appears, or an
>   `ensures` condition in which no parameter, `result` or `old` appears,
>   `Self` counting as a parameter of an operation or method. A constant
>   `ensures` condition is reported by this rule, not the next.
> - *About the arguments only:* an `ensures` condition in which neither
>   `result` nor an `inout` parameter appears outside `old(…)`. It is a
>   fact about the arguments, which the body cannot change: it belongs in
>   `requires`. The message says so: `ensures amount > 0 says nothing about
>   what withdraw did: it mentions neither result nor an inout parameter`.
> - *Restates a refinement:* a condition each of whose `&&` operands is
>   `x.value` compared with something the refinement predicate of x's type
>   already states, where x is `result` or a parameter declared with a
>   refined type of the package. An operand is stated when it is one of the
>   predicate's `&&` operands with `x.value` for `self`, or when it compares
>   `x.value` with an `Int64` literal (`<`, `<=`, `>`, `>=`, `==`, `!=`) and
>   the literal bounds of the predicate imply it: with `type Count = refined
>   Int64 where self > 0 && self <= 1000`, `result.value >= 0`, `result.value
>   != 0` and `result.value < 5000` all say nothing, `result.value > 1` does.
> - *Decided by its types:* a condition each of whose `&&` operands compares
>   an expression with itself (`x == x`, `x <= x`, `x != x`), or compares
>   `length(e)` or `byte_length(e)` with an `Int64` literal that every
>   length satisfies or none does (`>= 0`, `> -1`, `!= -1`, `< 0`).
>
> A narrowing or a minting (@wrappers) whose result is a capability with
> data fields MUST state an `ensures` block, not `ensures nothing`:
> otherwise nothing checked relates the data it gives out to what it was
> given (`BONE-CONTRACT-010`, at its name: `narrowing
> probes::LimitedModule.narrow states nothing about the data it gives out`,
> or `minting probes::limited …`). An operation is named after its
> capability, `module::Capability.operation`.
>
> Decided by the owner on …

**Spec 3.2.2, @empty-contracts.** Replace the section's text, from
"`--stats` also names, on standard error," to the end of the paragraph
"Nothing is run to find these; …", with:

> `--stats` also names, on standard error, the public functions that
> `ensures nothing`, among the top-level functions the view shows (so
> `--all` adds the private ones that do), so that a reviewer can ask of
> each whether it should say something:
>
> ```text
> contracts: ensures nothing: shop.orders::is_open, shop.orders::code
> ```
>
> The conditions that say nothing are errors (@vacuity), and so is a
> narrowing that states nothing, so a package that checks has none to
> name.

The listing of `--stats` output that `@empty-contracts` shows today
(`contracts: no postcondition: …`, `contracts: says nothing: …`) goes. So do
the bullets "No postcondition", "Constant", "Restates a refinement" and
"Narrowing states nothing", now in @vacuity and in 3.1.1.

### 3.3 Write sets

A write set says which parts of an `inout` parameter a function may
change. Every other part is, on return, what the caller passed: a frame
condition, stated once in the signature instead of as `ensures { e.texts ==
old(e.texts) }` for 33 fields. Value semantics makes it exact and cheap: a
part of a parameter changes only by an assignment to a place rooted in it,
or by passing such a place `inout`, both visible in the body's text, so the
compiler can infer the set of every function and check a declared one with
no run-time cost and no false alarm. It is checked as effects are:
inferred for private functions, declared by public ones, and a declared
set MUST contain what the body writes. It is not a run-time check, so the
design rule "Contracts are checked at run time" gains a sentence (3.3.4).

**Spec 3.3.1, new section in Contracts, after "Preconditions and
postconditions"**, labeled `<write-sets>`:

> == What a function writes <write-sets>
>
> A function's _write set_ says which parts of its `inout` parameters it
> may change. It is written `writes { … }` after the function's `effects`
> clause, a list of paths separated by commas or newlines, each the name of
> an `inout` parameter followed by any number of field names and tuple
> element numbers: `writes { e.globals, e.global_ids, out }`. A path that
> does not start with an `inout` parameter, or names a field or element its
> type does not have, a path given twice, and a path that is a part of
> another path of the clause, as `e.failures.pending` is of `e.failures`,
> are `BONE-CONTRACT-013`, at the path.
>
> *Meaning.* When the function returns normally, every part of an `inout`
> parameter that no path covers has the value it had on entry. A path
> covers its own part and every part inside it, so `writes { e }` allows
> every change to `e`, and an `inout` parameter that no path starts with is
> unchanged. In `ensures`, a part the write set does not cover equals its
> `old` value without a condition saying so.
>
> *What a body writes.* A body _writes_ these paths, the _inferred_ write
> set:
>
> - an assignment or compound assignment to a place rooted in an `inout`
>   parameter writes the place's path up to its first step that is not a
>   field or a tuple element: `e.globals += [g]` writes `e.globals`,
>   `e.helpers.maps[key].count = 1` writes `e.helpers.maps`, and `e = f()`
>   writes `e`;
> - passing such a place `inout`, to a function, an operation, a method or
>   a function value, or as the `inout` receiver of a method, writes the
>   place followed by each path of the callee's write set for that
>   parameter, its parameter name left out, up to the first step that is
>   not a field or a tuple element; for a callee whose write set is not
>   known, which is a call through a function value, a trait method called
>   through a type parameter, a capability operation and an implementation
>   method, it writes the place itself. So `bump(inout e.counters)` writes
>   `e.counters.hits` when `bump` writes `c.hits`, and `apply(inout e)`
>   through a function value writes `e`.
>
> The paths a body writes are found together for the functions of a cycle
> of calls, as the smallest sets that satisfy these rules. Assignments to
> `var` locals write nothing, whatever value they were given, and a lambda's
> body writes no parameter of its function (@lambdas).
>
> *Declared and inferred.* A public top-level function that has an `inout`
> parameter of a record or tuple type MUST declare its write set
> (`BONE-CONTRACT-011`, at the function's name), and the message gives the
> inferred one: `public function wasm::global writes e.globals, e.global_ids
> and declares no writes clause`. Any other function may declare one; a
> private function without one has its write set inferred. A declared write
> set MUST cover every path its body writes: a path it does not cover is
> `BONE-CONTRACT-012`, at the first assignment or call in source order
> that writes it, as `e.data += bytes writes e.data, which the writes clause
> of static_text does not allow`. A declared set may cover more than the
> body writes, as a declared row may contain more effects (@rows), so that
> a later version may write more without changing its callers' contract.
> An `inout` parameter of any other type, `inout Int64` or `inout
> List<Entry>`, may be named whole in a `writes` clause and is otherwise
> covered by the parameter's mode alone.
>
> The write set is checked when the program is checked, with no run-time
> cost: whatever the function does, a part it does not write is the value
> the caller passed (@value-semantics). Decided by the owner on …

**Spec 3.3.2, @parameter-modes.** After "An `inout` parameter is visible in
the callee's `ensures` clause with its final value, and `old(…)` gives its
value on entry. Decided by the owner on 2026-12-15.", insert:

> Which parts of an `inout` parameter the callee may change is its write
> set (@write-sets).

**Spec 3.3.3, Grammar.** Change `function := signature authority? effects?
contract* measure? block` to `function := signature authority? effects?
writes? contract* measure? block`, add

```text
writes          := "writes" "{" write_path ((","|NEWLINE) write_path)* "}"
write_path      := NAME ("." (NAME | INTEGER))*
```

and in the Notes replace "Clauses appear in the order `authority`,
`effects`, `requires`, `ensures`, `fails`, each at most once" with "Clauses
appear in the order `authority`, `effects`, `writes`, `requires`,
`ensures`, `fails`, each at most once; `writes` only on a top-level
function", and add `writes` to the contextual words: "`writes` is read as a
clause only after a signature; elsewhere it is an identifier."

**Spec 3.3.4, @purpose, Design rules.** After "*Contracts are checked at
run time*, in every execution. Static proof is not part of the
language.", insert: "What a function may write, like what it may do, is
part of its signature and is checked when the program is checked
(@write-sets)."

**Spec 3.3.5, @bone-contracts.** After "`--stats` reports …", insert:

> The view shows a declared `writes` clause as written. A function shown
> that has an `inout` parameter and no `writes` clause, a private one under
> `--all`, is preceded by its inferred write set as a comment, `// writes {
> x.a }`, so the frame of every function is shown whether or not it is
> declared.

**Spec 3.3.6, @bone-diff.** In the list of facets, after "`requires` and
`ensures` clauses added and removed", insert "write set paths added and
removed (`writes added: e.data`, `writes removed: e.texts`)", and replace
the table's first two rows with:

> | Only `requires` removed, `ensures` added or `writes` paths removed | guarantees more / demands less (compatible for callers) |
> | Only `requires` added, `ensures` removed or `writes` paths added | guarantees less / demands more (may break callers) |

A path replaced by a longer one (`e.failures` by `e.failures.pending`) is
reported as one removed and one added, which is "changed (unknown)" by the
third row; question 12 asks whether to classify it as a removal.

**Spec 3.3.7, the language at a glance.** In `bank/account.bone` and in
@contracts-view, `withdraw` becomes:

```bone
/// Takes amount out of an active account that holds enough.
public function withdraw(account: inout Account, amount: Int64) -> ()
effects { pure }
writes { account.balance }
requires {
    amount > 0
    can_withdraw(account, amount)
}
ensures { account.balance == old(account.balance) - amount }
```

and `can_withdraw` gains `ensures nothing` after `effects { pure }`. The
bullet "`withdraw` is `pure`: it performs no effects. It changes only its
`inout` argument, and the caller sees the new value when it returns."
becomes: "`withdraw` is `pure`: it performs no effects. It changes only
the balance of its `inout` argument, as its `writes` clause says and the
compiler checks, and the caller sees the new value when it returns; so the
state is unchanged without a condition saying so." The byte counts after
the listing are measured again.

### 3.4 Codes

`BONE-CONTRACT` ends at `007` (`005` is retired); codes are not reused.

| Code | Phase | Meaning |
| --- | --- | --- |
| `BONE-CONTRACT-008` | contracts | A public function that returns a value or has an `inout` parameter and states no `ensures` clause (@preconditions). |
| `BONE-CONTRACT-009` | contracts | A condition that says nothing (@vacuity). |
| `BONE-CONTRACT-010` | contracts | A narrowing or minting of a capability with data fields without an `ensures` block (@vacuity). |
| `BONE-CONTRACT-011` | contracts | A public function with an `inout` parameter of a record or tuple type and no `writes` clause (@write-sets). |
| `BONE-CONTRACT-012` | contracts | A write that the declared write set does not cover (@write-sets). |
| `BONE-CONTRACT-013` | types | A malformed `writes` path: not an `inout` parameter, no such field or element, given twice, or inside another path (@write-sets). |
| `BONE-PARSE-017` | loading and syntax | Also: an empty `requires` or `ensures` block. |

The rows go in the codes table (@codes) after `BONE-CONTRACT-007`, the
`BONE-PARSE-017` addition as an "Also:" row in the table of the syntax
phase. `-008` to `-012` need every function's write set and the call
graph, which the contracts phase has; `-013` is about names and types.

**Status tables.** Contracts chapter: rows "`ensures nothing`; public
functions state `ensures` (`BONE-CONTRACT-008`)", "Conditions that say
nothing are errors (`BONE-CONTRACT-009`, `-010`)", "Write sets, inferred,
declared and checked (`BONE-CONTRACT-011` to `-013`)", Implemented when
built. Tooling: the row "Reports of contracts that say nothing and of public
functions with no postcondition (`bone contracts --stats`)" becomes
"Functions that ensure nothing named by `bone contracts --stats`; inferred
write sets in the view; write sets in `bone diff`".

**Changes since v0.1.** Four lines:

> - A public function that returns a value or has an `inout` parameter,
>   other than the entry point, states `ensures`, or `ensures nothing`
>   (`BONE-CONTRACT-008`); an empty `requires` or `ensures` block is
>   `BONE-PARSE-017` (@preconditions).
> - A condition that says nothing, and a narrowing or minting that states
>   nothing, is an error (`BONE-CONTRACT-009`, `-010`); `bone contracts
>   --stats` no longer names them (@vacuity).
> - A public function with an `inout` parameter of a record or tuple type
>   declares its write set, `writes { … }` (`BONE-CONTRACT-011`, `-012`);
>   `writes` and `nothing` are contextual words (@write-sets).
> - `--evidence` runs a function that `ensures nothing`, and says `(it
>   ensures nothing)` (@evidence-status).

### 3.5 What else is needed

**The cost of a contract is the program's cost.** Contracts run on every
call, in `compiler/` too: a postcondition on `i64_add` runs once per
instruction the compiler emits. @data-gaps already says that `old(…)` of an
`inout` argument, other than under `length` or `byte_length`, copies it,
"and appending one element per such call is quadratic". So the contract of
an encoder says `length(code.bytes) == old(length(code.bytes)) + 1 &&
code.bytes[length(code.bytes) - 1] == 0x7C`, not `code.bytes ==
old(code.bytes) + [0x7C]`; the write set says that `code.calls` is
unchanged, for free. No rule is proposed (question 13); the stages carry a
budget: building `compiler/` from the seed and `bone check compiler` no
more than 10% slower than before the contracts.

**Evidence needs well-formed inputs.** Most of the compiler's records are
tables that refer to one another by index (`Outline`, `Shapes`, `Ir`,
`Emitter`), and a generated one is almost never well formed: 64 of the
defects above are indexes out of range. Two honest ways to close such a
hole: a `requires` that states what the function needs, which turns those
inputs into refused ones (and, when nearly every generated input is
refused, into "not run: no generated input satisfied its requires"); or
test calls, which give well-formed values both as inputs and to the
generator ("the values the tests built are kept by type"). The first is
the contract the function should state; the second is the evidence. A
test cannot read the prelude, since tests receive only an `Authority`
(@tests), so tests that run the pipeline past the parser need a pure entry
into it that takes source texts (section 7, stage 0). Static checks
(roadmap step 3) later exclude inputs no caller produces; until then a
`requires` is the way to say so.

**A contract is not its body.** For one-line functions the obvious
`ensures` is the body again (`is_keyword`, `code_integer_overflow`).
Restating the body adds cost and no meaning, and a reviewer cannot tell it
from a contract. Those functions say `ensures nothing` (question 7); the
stages require that every `ensures` written in `compiler/` be checked
against one mutated body (section 7, stage 4).

**`--evidence` cannot see a weak contract.** "held" says the function
honored what it states, not that what it states is much. A later check
could measure strength: on each input, evaluate `ensures` with other
values in place of `result` and count how many it accepts. It is not part
of this step (question 14).

## 4. Example contracts

Eight contracts written in a copy of `compiler/` and run with
`bone contracts --evidence compiler <targets>` (5.7 s for the eight; the
write sets are not built and appear as they would be written). Then three
bodies were mutated to see whether the contract notices.

**`wasm_encode::unsigned`, an encoder.** A contract helper decodes what was
written, so the postcondition says what LEB128 means, not how it is
written:

```bone
/// value as unsigned LEB128: seven bits to a byte, the lowest first, each
/// byte but the last with its high bit set.
public function unsigned(out: inout Bytes, value: Int64) -> () effects { pure }
requires { value >= 0 }
ensures { read_unsigned(out, old(length(out))) == (value, length(out)) }
```

(`read_unsigned` is a private 12-line decoder, shown in the view because
the contract calls it.) Held on 200 generated inputs. With `bit_and(rest,
63)` for `bit_and(rest, 127)`: broken on 45 of 200, shrunk to `out = [],
value = 192`. The `requires` moves a hole: 22 encoders that pass a block
type or an index to `unsigned` (`block`, `br`, `local_get`, …) stopped on
"-1 is not a byte" with `ensures { true }`; with this `requires` they break
`unsigned`'s precondition instead, and each states `requires { index >= 0
}` in turn, which is what their documentation already says.

**`wasm_encode::i64_add`, one of 70 instruction encoders.**

```bone
public function i64_add(code: inout Code) -> () effects { pure }
writes { code.bytes }
ensures { length(code.bytes) == old(length(code.bytes)) + 1 && code.bytes[length(code.bytes) - 1] == 0x7C }
```

Held on 200. The write set says the calls are untouched; `old` is taken
only of a length, so nothing is copied.

**`wasm_encode::call`.**

```bone
/// A call of target, whose index `encode` writes.
public function call(code: inout Code, target: Int64) -> () effects { pure }
writes { code.bytes, code.calls }
requires { target >= 0 }
ensures {
    length(code.bytes) == old(length(code.bytes)) + 6
    code.bytes[old(length(code.bytes))] == 0x10
    length(code.calls) == old(length(code.calls)) + 1
    code.calls[length(code.calls) - 1] == (old(length(code.bytes)) + 1, target)
}
```

Held on 200.

**`wasm::global`, an emitter that interns.**

```bone
/// The index of the global named name, added on first use as a mutable
/// global of value_type.
public function global(e: inout Emitter, global_name: Text, value_type: Int64) -> Int64 effects { pure }
writes { e.globals, e.global_ids }
ensures {
    result >= 0 && result < length(e.globals)
    get(e.global_ids, global_name) == Option.some(result)
    e.globals[result].value_type == value_type
    length(e.globals) - old(length(e.globals)) <= 1
}
```

Held on 200 generated `Emitter`s. With the type written as `0x7E` always:
broken on 200 of 200. The third line states something the body does not
check: that a name is never asked for with two types. The write set tells
a reader that the other 33 fields are untouched, which no `ensures` here
could say cheaply.

**`digest::hexadecimal`, a renderer, checked against a second reading.**

```bone
public function hexadecimal(bytes: Bytes) -> Text effects { pure }
ensures {
    byte_length(result) == 2 * length(bytes)
    all i in 0 .. length(bytes) { to_int_base(slice(result, 2 * i, 2 * i + 2), 16) == Option.some(bytes[i]) }
}
```

Held on 200.

**`digest::fingerprint`.**

```bone
public function fingerprint(text: Text) -> Text effects { pure }
ensures { byte_length(result) == 16 && to_int_base(slice(result, 0, 8), 16) != Option.none && to_int_base(slice(result, 8, 16), 16) != Option.none }
```

Held on 200. What a fingerprint is (the first 16 digits of a SHA-256) stays
in its documentation: stating it would be the body again.

**`contract_view::percent`, a contract that states a tolerance.**

```bone
public function percent(view: Int64, source: Int64) -> Text effects { pure }
requires { view >= 0 && source >= 0 && view <= 9_000_000_000_000_000 / 1000 }
ensures { source == 0 || abs(tenths_shown(result) * source - 1000 * view) * 2 <= source }
```

Held on 11 test calls and 200 generated inputs. With the tie rule replaced
by "round half up", it still held: the contract says "within half a tenth",
and the tie rule ("as printf rounds the nearest double") is the business of
the test, which does fail. That is the right division: the contract states
what a caller may rely on; a test pins the exact choice.

**`trials::cut`, strengthened.** Today `ensures { byte_length(result) <= 243 }`:

```bone
/// A text on one line, its first 240 bytes and `...` when it is longer.
public function cut(text: Text) -> Text effects { pure }
ensures {
    byte_length(result) <= 243
    !contains(result, "\n") && !contains(result, "\r")
    byte_length(text) > 240 || byte_length(result) == byte_length(text)
    byte_length(text) <= 240 || ends_with(result, "...")
}
```

Held on 200.

**`parser::parse`, a parser that fails.**

```bone
public function parse(source: Bytes) -> File
effects { fails<List<Diagnostic>> }
ensures {
    all i in 0 .. length(result.declarations) {
        result.declarations[i].span.start < result.declarations[i].span.end
        && result.declarations[i].span.end <= length(source)
        && (i == 0 || result.declarations[i - 1].span.end <= result.declarations[i].span.start)
    }
}
```

Held on 8 test calls and 200 generated inputs, 3 of which returned: random
bytes rarely parse, so the evidence is the test calls. A parser's
generated inputs should come from the tests' values (section 7, stage 0).

**Written, not run.** `lexer::is_keyword` and the 41 constants: `ensures
nothing`, the body being the definition. `tools::tool_main` takes
capabilities and is not run; its contract can bound the exit status it
returns, `ensures { result >= 0 && result <= 255 }`, checked on every run of
`bone`, and that is about all it can say.

## 5. Questions

1. **Which functions must state `ensures`.** The roadmap: "public functions
   state `ensures` or say `ensures nothing`". Options: (a) public
   top-level functions whose result type is not `()` or that have an
   `inout` parameter, the rule `--stats` uses for "no postcondition"; (b)
   every public function; (c) (a) plus capability operations, trait method
   declarations and implementation methods. *Recommend* (a): a function
   that returns `()` and writes nothing can only say something about its
   arguments, which @vacuity rejects in `ensures`. Operations and methods
   can follow once methods are run by `--evidence` (they are not, @diff-inputs).
2. **The entry point.** Its result is the exit status (@entry). Options:
   (a) exempt; (b) included, so 573 corpus entry points write `ensures
   nothing` or a status range. *Recommend* (a): the host already checks the
   status, and 573 `ensures nothing` lines would say nothing.
3. **Language rule or opt-in.** Options: (a) an error in `bone check` for
   every package; (b) only for packages whose manifest asks, with a new
   manifest line; (c) only a report of `--stats`, as today. *Recommend* (a):
   "Public functions declare what they may do" (@purpose) already holds for
   effects in every package, and a rule that holds only where asked does
   not make contracts trustworthy. The cost is one migration (section 6).
4. **Spelling.** Options: (a) `ensures nothing`; (b) an empty block
   `ensures { }`; (c) an annotation. *Recommend* (a): (b) reads as an
   accident, and the design needs empty blocks to be errors.
5. **A reason with `ensures nothing`.** Options: (a) none; the
   documentation comment says why; (b) a text, `ensures nothing "the body is
   the definition"`. *Recommend* (a): compact, and the view already shows
   the comment.
6. **Is a write set a contract, checked statically?** The design rules say
   "Contracts are checked at run time … Static proof is not part of the
   language." A write set is checked when the program is checked, as
   effects are. Options: (a) it is part of the signature, like effects, and
   the design rule gains the sentence of 3.3.4; (b) also check it at run
   time, comparing the parts not covered with their `old` values (a copy of
   each `inout` argument per call). *Recommend* (a): the check is exact, by
   value semantics, and (b) costs a copy and finds nothing.
7. **Definitions.** A predicate or query whose body is one expression is
   the definition other contracts use (`can_withdraw` in
   `withdraw`'s `requires`; about 70 public functions of `compiler/` are one
   `return`). Options: (a) `ensures nothing`; (b) the view shows the body of
   a pure public function whose body is one `return`, as its contract; (c)
   restate the body in `ensures`. *Recommend* (a) now, and (b) as a
   proposal of its own: it would let a reader see what `can_withdraw`
   means, but it changes what the view is, and (c) doubles the cost for no
   meaning.
8. **Which `inout` parameters need a declared write set.** The roadmap:
   "an `inout` record's write set". Options: (a) records and tuples, on
   public functions; (b) every `inout` parameter, so `out: inout Bytes`
   writes `writes { out }`. *Recommend* (a): for any other type the only
   write set is the whole parameter, which the mode already says.
9. **Where vacuity is an error.** Options: (a) the conditions of every
   declaration, private ones included; (b) only what `--stats` examines
   today: top-level functions shown in the view. *Recommend* (a): the rules
   are sure, and a private function with `requires { true }` misleads its
   reader as much.
10. **An `inout` parameter that is never written.** Not in the roadmap. Its
    inferred write set is empty: the mode promises a change that never
    happens. Options: (a) an error; (b) named by `--stats`, as `never
    written: m::f inout p`; (c) nothing. *Recommend* (b): a function stored
    as a value of a type with an `inout` parameter may rightly not write
    it, so an error would need an exception. None of the 89 public
    `Emitter` functions has an empty set.
11. **Over-declared write sets.** Options: (a) allowed, as a declared row
    may hold more effects (@rows); (b) an error. *Recommend* (a), for the
    same reason rows allow it: a public function may keep room to write
    more without changing its contract.
12. **A narrower path in `bone diff`.** `writes { e.failures }` becoming
    `writes { e.failures.pending }` writes less. Options: (a) reported as
    removed plus added, "changed (unknown)"; (b) classified as a removal,
    "guarantees more". *Recommend* (b): it is decidable from the paths, and
    "unknown" for a narrowing would punish the change the design wants.
13. **A rule for the cost of contracts.** Options: (a) none; the stages
    measure, and @data-gaps already says what copies; (b) a warning for
    `old(e)` of an `inout` argument the body appends to. *Recommend* (a)
    now; Bone has no warnings yet, and the budget in the stages catches the
    case that matters.
14. **Strength of a contract.** "Strong enough to carry meaning" (@purpose)
    is not measured by `held`. Options: (a) later: `--evidence` reports how
    many other results an `ensures` accepts; (b) now, as part of the
    criterion. *Recommend* (a): it needs a new probe export, and the
    criterion below gets most of the value from the class rule and mutated
    bodies.
15. **What "checked by `--evidence`" means for v0.2.** The roadmap: "Public
    functions of `compiler/` state real contracts, checked by
    `--evidence`". Options: (a) the criterion of section 7.2: every rule of
    this design holds in `compiler/`, `ensures nothing` only in the classes
    that have nothing to say, and every public function `--evidence` can
    run is held, with no defect, in two minutes; (b) (a) without "no
    defect", leaving inputs no caller produces to static checks (step 3);
    (c) a share, such as 80% held. *Recommend* (a): a defect on an input
    the signature admits is a hole in the contract, and closing it with a
    `requires` is what "real contracts" means. The 115 functions concerned
    (section 1) are part of the work.
16. **The prelude.** Its public functions are checked with every package,
    so (a) of question 3 makes the prelude state `ensures` or `ensures
    nothing` (about 32 of its 54 lack one) before the rule is enforced. Options: (a)
    yes; (b) exempt the prelude. *Recommend* (a): it is the most called
    code there is, and its text functions have real postconditions
    (`length(split(t, s)) >= 1`, `starts_with(result, …)`).

## 6. Impact

- **`compiler/`:** 405 public functions gain `ensures` or `ensures
  nothing`; 168 have an `inout` parameter of a record type and gain
  `writes` (the 89 `Emitter` functions, the `Code` encoders, and 7 others);
  about 115 gain or tighten a `requires` to close a defect; tests that run
  the pipeline are added. The contract view grows from 7.8% of the source
  to an estimated 11% (11.0% with `ensures { true }` on all, measured).
- **Corpus (`tests/programs`, `tests/packages`, `tests/probes`):** 54
  non-entry public functions in 23 packages gain a clause; 2
  programs that test `requires false` and `ensures false` on purpose get a
  condition that mentions a parameter; 2 that test narrowings and mintings
  get an `ensures`. Their expected outputs, if they quote lines, are
  regenerated.
- **Tool fixtures:** about 410 functions in 62 directories, and 9 expected
  files that say "states no ensures" or "without ensures". Fingerprints in
  expected outputs change with every edited declaration; the fixtures'
  tests are about other things, so most take `ensures nothing`.
- **Examples:** 17 functions in 6 examples. They are the place for real
  postconditions, written by hand.
- **The prelude:** about 32 functions; the specification's listings: 49
  functions in 17 listings, and the byte counts of "The language at a
  glance".
- **`--stats` output:** the line `contracts: no postcondition: …` and the
  `says nothing` lines go; `ensures nothing` is counted and named.

## 7. Stages

### 7.1 Order and sizes

Each stage ends with the fast suite passing and the seed updated where the
compiler's own source needs the new syntax. The seed has to accept a
syntax before `compiler/` may use it, so syntax comes first and
enforcement last.

0. **Measure and prepare** (small, one agent). A pure function in
   `compiler/` that checks a program given as source texts with a prelude
   text, so that tests can run the pipeline past the parser; one test that
   uses it on a 20-line program, to measure whether its recording fits the
   limits of @diff-inputs (160,000,000 steps, 256 MiB). Baseline times for
   building `compiler/` from the seed and `bone check compiler`. Risk: the
   checker needs the whole prelude, whose text a test must then hold as a
   literal; if it does not fit the limits, evidence for the back half
   stays on generated inputs and `requires`.
1. **Syntax, view and diff** (medium, about 500 lines of Bone, one agent).
   `ensures nothing` and `writes { … }` parsed, formatted, shown and
   compared (3.1.3–3.1.5, 3.3.3, 3.3.5, 3.3.6); `-013`; empty blocks
   `BONE-PARSE-017`; `--evidence` runs functions that ensure nothing. No
   function is yet required to state anything. Specification text of 3.1,
   3.3.1–3.3.6 and the codes, as "Agreed, not yet implemented" rows.
   Reseed.
2. **Vacuity as errors** (small, about 300 lines, one agent). The two new
   rules and `-009`, `-010` in the contracts phase; `--stats` names
   functions that ensure nothing; the 4 corpus packages and the
   `contracts_cli` fixtures updated. `compiler/` has no vacuous condition
   today, so nothing there changes.
3. **Write sets** (medium, about 700 lines, one agent). The inferred set of
   every function, a fixpoint over the call graph as rows are inferred;
   `-012` for declared sets; the inferred set in the view. `-011` is built
   but reported only from stage 5. Risk: callees through values make sets
   whole; measure how many public sets of `compiler/` come out `{ e }`.
4. **Contracts across `compiler/`** (large, six agents in parallel, each
   on its own files and worktree; Opus for the work, one review pass by
   another agent per part). Each agent writes `ensures` or `ensures
   nothing` by the class rule (7.2), `writes` where needed, the `requires`
   that close its defects, and for each module mutates one body per ten
   functions to show the contract notices; runs `bone contracts --evidence
   compiler <its targets>` (seconds) and the fast suite; keeps the cost
   budget. The parts, by files:

   | Part | Modules | Public functions |
   | --- | --- | --- |
   | A | `wasm_encode` | 82 |
   | B | `wasm_emit` (interning, static data, the runtime's codes and globals) | 77 |
   | C | the other `wasm_emit_*` files | 54 |
   | D | `lexer`, `parser`, `format`, `syntax`, `types`, `ir`, `resolver`, `typecheck`, `digest` | 53 |
   | E | `declarations`, `contract_diff`, `contract_view`, `mentions`, `narrowing`, `reach`, `merge`, `patch`, `authority_view`, `inspect` | 59 |
   | F | `probes`, `probe_inputs`, `probe_values`, `trials`, `evidence`, `behavior`, `tools`, `report`, `main`, `load`, `wasm_build` | 88, 27 of them tools |

   A and B depend on stage 3 for `writes`; D, E and F can start after
   stage 1. Risk: contracts that restate bodies; the review pass and the
   mutations are the check. Risk: run-time cost on hot functions (A, B, C);
   the budget is the check.
5. **Enforcement and migration** (medium, mechanical, one agent).
   `BONE-CONTRACT-008` and `-011` reported; the prelude (about 32 functions), the
   corpus (54), the tool fixtures (about 410) and the specification's
   listings take `ensures nothing` or a real postcondition, the examples
   (17) real ones written by hand; expected outputs regenerated. The
   message of `-011` gives the inferred set, so `writes` clauses are pasted,
   not written. Reseed.
6. **The criterion** (small): run 7.2 and record the numbers in the commit
   that closes the step.

### 7.2 The v0.2 criterion

"Public functions of `compiler/` state real contracts, checked by
`--evidence`" is met when, on `compiler/`:

1. `bone check` passes with every rule of this design: each public function
   states `ensures` or `ensures nothing`, each with an `inout` record or
   tuple declares its write set, and no condition says nothing.
2. `ensures nothing` appears only on constants (no parameters), on
   predicates and queries whose body is the definition other contracts or
   callers use, and on functions that take a capability; every encoder,
   emitter, transformer, renderer and parser states an `ensures` block.
   Today's counts put that near 95 `ensures nothing` and 318 `ensures`.
3. `bone contracts --evidence --stats compiler` reports every public
   function it can run as held: none broken, none stopped on a defect, none
   "not run" for a reason other than taking a capability, and none that
   returned on no input.
4. It takes at most two minutes on this machine (17 s today for 413 trivial
   contracts).
5. Building `compiler/` from the seed and `bone check compiler` are at most
   10% slower than the baseline of stage 0.
