# Specification text: internal authority, stages 4, 6 and 7

Status: approved by the owner on 2026-12-25: the text of stages 4, 6 and 7,
every recommendation of its questions (4.1 to 4.4, 6.1 to 6.8, 7.1 to 7.5
and 11.1), a wrapper of `LimitedModule` that only runs probes in place of
probes taking a function, and the fix of example (d). Stages 4, 6 and 7
are built (2026-12-25; [internal-authority.md](internal-authority.md),
section 10), and so is the loader of section 12: it reads each package's
files through `subdirectory`. Written on 2026-12-24,
it gives the
text of stage 4 (narrowing in the tools: design 5), stage 6 (lambdas
capturing capabilities: design 7, with questions 10 and 11) and stage 7
(`bone contracts --authority` and the guarantees: design 8 and 9), the codes,
the questions the text must settle, the measured impact, a plan for building
each stage, and what `compiler/` gains. Stages are those of
[internal-authority.md](internal-authority.md), section 10; stages 0, 1, 2,
3 and 5 are built ([internal-authority-spec.md](internal-authority-spec.md),
[internal-authority-spec-3-5.md](internal-authority-spec-3-5.md)).

Each rule says where it goes in `docs/specification.typ`: the section label
and the sentence it follows or replaces, quoted as the specification reads
at 837e33f0. "Decided" quotes the design or its section 11, which the owner
accepted on 2026-12-19. Rules end "Decided by the owner on <date>." until
they are approved; a rule that only words a decision of 2026-12-19 carries
that date. The text assumes every recommendation of sections 4, 7 and 10;
each question says what changes if another option is chosen.

## 1. Codes

Codes are not reused after they are retired. With the recommendations, no
stage needs a new code: stage 4 and stage 7 change tool output only, and
stage 6 widens or narrows the meanings below. Each change goes in `@codes`,
and in the table of `@diagnostics` where the code has a row there
(`BONE-AUTHORITY-001`, `BONE-PARSE-016`).

| Code | Stage | Meaning, changed |
| --- | --- | --- |
| `BONE-TYPE-042` | 6 | No longer: a lambda's capture. Still: a value that must be data and is or holds a capability or a bound operation, a lambda's parameter or result, a capability's data field (question 6.6). |
| `BONE-EFFECT-007` | 6 | Replaces "a function value given for a function type with a closed row whose effects depend on a capability" with: a function value given for a function type whose row is not an effect-row parameter, when its effects are on a capability or it carries authority (a bound operation, or a lambda that captures a capability, a bound operation or a value that holds one), other than as a result under `derives_from` (question 6.3). The rest stays. |
| `BONE-EFFECT-010` | 6 | Adds what the compiler reports today and the specification does not state: an effect on a capability in the row of a function type. Except: the row of a result type may name the parameter its `authority` clause names, or `Self` (question 6.4). |
| `BONE-PARSE-016` | 6 | "on a function whose result is not a capability" becomes "on a function whose result is neither a capability nor a function type". |
| `BONE-AUTHORITY-001` | 6 | Adds: a returned bound operation or lambda that carries authority whose sources are not the one its `authority` clause names, or that a function without the clause returns. |
| `BONE-OWNERSHIP-006` | 6 | "A capability or bound operation moved out of a `borrow` or `inout` parameter" becomes "… out of a `borrow` or `inout` parameter, `Self` or a wrapper's source in its operations, a lambda's capture included" (questions 6.2, 6.5). |

`BONE-OWNERSHIP-001` keeps its meaning; calling a bound operation held in a
local stops being one (question 6.1).

## 2. Stage 4: narrowing in the tools

Decided (5): "A *narrowing* is a function or operation with `authority {
result derives_from p }` whose result has the type of `p`, or a wrapper of
it. Its `ensures` states how the result relates to `p` […] Nothing else is
special: It is checked on every call; a narrowing that widens stops the
program with `BONE-RUNTIME-ENSURE-VIOLATION`." "`bone diff` reports a
narrowing whose `ensures` lost or reworded a clause as `authority: narrowing
guarantees less`, and `bone contracts --stats` names a narrowing with data
fields and no `ensures` (`narrowing states nothing`)." 3.2: "minting a
logical capability is building a wrapper whose source is an `Authority` or
derives from one." Section 9: "A narrowing with no `ensures` narrows nothing
that is checked."

**2.1 `@wrappers`, minting and narrowing.** After the paragraph that ends
"nor on one in a tuple that a call returns. Decided by the owner on
2026-12-23.", insert:

> *Minting and narrowing.* A function or operation whose result is
> `capability C` gives out a `C`. It _narrows_ when its `authority` clause
> names a parameter of type `capability C`, or `Self` in an operation of `C`
> or of a capability that implements the interface `C`: what it gives out
> has the type of what it derives from, and its `ensures` says how it is
> weaker, `result.limit <= limit`, with `requires` saying what may be asked.
> Every other function or operation that gives out a `C` _mints_ one: from a
> capability of another type, as `restrict` below builds a `ReadOnlyFiles`
> from a `Files` and `appoint` (@capabilities) an `Approver` from an
> `Authority`, or from nothing. Minting a wrapper is the other way to
> narrow: fewer operations instead of smaller data, and a wrapper of a
> narrowed value narrows further. A narrowing declared in an interface binds
> every implementation (@interfaces), so an implementation's operation that
> returns the interface's type derived from `Self` narrows too. Nothing else
> about either is special: their contracts are checked on every call, so a
> narrowing that gives out more than its `ensures` allows stops the program
> with `BONE-RUNTIME-ENSURE-VIOLATION`; and one with no `ensures` narrows
> nothing that is checked. The tools report both (@empty-contracts,
> @bone-diff). Decided by the owner on <date>.

**2.2 `@empty-contracts`.** After the bullet *Restates a refinement*, insert:

> - *Narrowing states nothing:* a narrowing or a minting (@wrappers) whose
>   result is a capability with data fields, and that has no `ensures`:
>   nothing that is checked relates the data it gives out to what it was
>   given. It is named `contracts: narrowing states nothing:
>   probes::LimitedModule.narrow`, or `contracts: minting states nothing:
>   probes::limited`, and not also under no postcondition. An operation is
>   named after its capability, `module::Capability.operation`. Decided by
>   the owner on <date>.

In the last paragraph, replace "Methods, capability operations and `fails`
guards are not examined." with "Methods and `fails` guards are not
examined, nor are capability operations, except by the rule for narrowings,
which examines the operations of every capability the view shows."

**2.3 `@bone-diff`, narrowings.** After the table of contract changes,
insert:

> *Narrowings.* A function or operation that narrows or mints the same
> capability in both versions (@wrappers), and whose `ensures` or
> `requires` lost a clause or had one reworded (a clause the old version has
> and the new one does not, whatever the new one adds), gets a facet line
> after its `contract:` line, whatever that line says: `authority: narrowing
> guarantees less`, or `authority: minting guarantees less`; for an
> operation, after its name, `authority: narrow: narrowing guarantees less`.
> A `requires` removed demands less of callers, and lets the function give
> out more. The `authority:` line of the summary counts these declarations:
> `…; 1 narrowing guarantees less`. Decided by the owner on <date>.

In *Summary*, replace "The `authority:` line counts the capability
parameters and the holds added and removed." with "The `authority:` line
counts the capability parameters and the holds added and removed, and the
narrowings and mintings that guarantee less (@bone-diff)."

**2.4 Status table** of the chapter Contract tooling: a row "Narrowings and
mintings in `bone contracts --stats` and `bone diff`", Implemented when
built. **Changes since v0.1:** none; no program is affected, and the tools'
output is not a program.

**2.5 Example.** With the listing of `@capabilities` ("A logical permission
that carries data"), a new version whose `narrow` reads `ensures {
result.limit >= 0 }`:

```text
changed public capability approval::Approver
  operation was: function narrow(at_most: Int64) -> capability Approver authority { result derives_from Self } effects { pure } ensures { result.limit <= limit }
  operation now: function narrow(at_most: Int64) -> capability Approver authority { result derives_from Self } effects { pure } ensures { result.limit >= 0 }
  ensures added: narrow: result.limit >= 0
  ensures removed: narrow: result.limit <= limit
  contract: changed (unknown)
  authority: narrow: narrowing guarantees less

summary
  public API: 0 added, 0 removed, 1 changed in signature or shape
  authority: changed in 1 declaration (0 capability parameters added, 0 removed; 1 narrowing guarantees less)
  contracts: 0 compatible, 0 may break callers, 1 unknown
  …
```

The first six lines are today's output (measured, section 3); the facet line
and the summary's count are new.

## 3. Stage 4: measured impact

Measured with `bone` built from 837e33f0 (`build/bone diff` and `build/bone
contracts --stats` on probe packages and on the repository).

- **Programs: none change.** Stage 4 changes no rule of the language.
- **`bone contracts --stats compiler`** names one more line and moves one:
  `probes::LimitedModule.narrow` (`compiler/probes.bone:168`, data field
  `limits`, `requires { within(to, limits) }`, no `ensures`) becomes
  `narrowing states nothing`, and `probes::limited` (line 178) moves from
  `no postcondition` to `minting states nothing`. `compiler/main.bone:120`
  (`NoProbeModules.load`) and `compiler/host.bone:44` mint a
  `ProbeModule`, which has no data fields, so nothing is named. Adding
  `ensures { result.limits == to }` and `ensures { result.limits == limits
  }` quiets both, and can be done now (section 12).
- **`prelude/`**: `subdirectory` (twice) and `share` narrow, `read_only`
  mints; the prelude is never shown, and none of its capabilities has data
  fields. **`examples/`**: `examples/word_count/tests.bone:70`
  (`FixedTree.subdirectory`) narrows `ReadDirectory`, which has no fields;
  nothing is named.
- **Fixtures:** no expected output changes. `tests/contracts_cli` runs
  `--stats` on `package`, `vacuity`, `evidence` and `authority`; the only
  capability with data fields among them, in `fields`, states `ensures` on
  both `narrow` and `appoint`. In `tests/diff_cli`, `fields` and `authority`
  change no clause of a narrowing or minting.
- **Today**, measured on a probe pair: removing `requires { at_most > 0 }`
  from `narrow` and rewording its `ensures` reports `contract: changed
  (unknown)` and nothing about authority; removing a top-level narrowing's
  only `ensures` reports `guarantees less / demands more (may break
  callers)`, the same as for any function.
- **Rules the compiler follows that the specification does not state,**
  found on the way and left to stage 7 (question 7.4): a change of a
  function's `authority` clause (`derives_from approver` to `derives_from
  root`) is no facet of `bone diff`; it shows only in the changed lines.

## 4. Stage 4: questions for the owner

1. **What a narrowing is.** The design defines it as a function "whose
   result has the type of `p`, or a wrapper of it", and 3.2 calls building
   a wrapper from its source minting, so `appoint`, `grant` and `restrict`
   are both. Stage 7 lists "the functions that mint or narrow it" apart, and
   `bone diff` gains "a new minting function". Options: (a) a narrowing
   gives out the type it derives from (`narrow`, `subdirectory`, `share`);
   every other function that gives out a `C` mints it, wrapping included,
   and the tools treat both alike (2.1 to 2.3, with `minting states
   nothing` and `minting guarantees less`); (b) the design's wording: same
   type or a wrapper of it is a narrowing, and minting is only what derives
   from nothing or from an unrelated type; (c) as (a), but the tools report
   narrowings only. *Recommend* (a): one division that both 3.2 and 5 agree
   with, and a wrapper minted with data (`limited`, `grant`) needs its
   `ensures` as much as a narrowing does; `limited` is the case in
   `compiler/`.
2. **Does a `requires` count?** The design names only `ensures` lost or
   reworded. But in example (a) of the design, removing `narrow`'s `requires
   { account == Option.none || account == Option.some(to) }` lets any
   caller narrow to any account, while `ensures { result.account ==
   Option.some(to) }` still holds: the narrowing widens, and `bone diff`
   calls the change compatible for callers. Options: (a) a clause of
   `requires` or `ensures` lost or reworded (2.3); (b) `ensures` only, as
   the design says. *Recommend* (a).
3. **When "states nothing" applies.** Options: (a) no `ensures` at all, as
   the design says (2.2); (b) no `ensures` clause that names a data field of
   `result`. *Recommend* (a): syntactic and certain, like the other rules
   of `@empty-contracts`; (b) would also catch `ensures { result.limit >= 0
   }`, which says little, but such judgments are what the rules decline.
4. **One line or two.** A public top-level minting or narrowing with no
   `ensures` already appears under `no postcondition`. Options: (a) it is
   named once, under the narrowing rule (2.2); (b) under both. *Recommend*
   (a): the narrowing line says more, and says why it matters.

Settled without a question: interfaces have no fields, so an interface's
narrowing and its implementations' are never named by 2.2 but are reported
by 2.3; a capability operation is named `module::Capability.operation`,
which is how it is called, since a target names only top-level declarations
(@declaration-targets); narrowings take a capability, so `bone diff` never
runs them ("not run: takes a capability", as today).

## 5. Stage 6: lambdas capturing capabilities

Decided (7): "A lambda may capture a capability, a bound operation or a
value holding one. Capture *moves* it into the lambda, as `let copy = name`
would, so `BONE-OWNERSHIP-001` applies to later uses. The lambda's row names
the captured capability's effects in the creating function's terms, and the
lambda value is move-only, like a bound operation: it can be passed by value
(moved), `borrow`ed or held in a local, but not copied. Calling it through a
local or a `borrow` parameter does not move it (open question 10). It may be
returned when the function states `authority { result derives_from p }`,
with the result type's row naming `p`; it cannot be stored in a record or
enum field, whose type cannot name a local (open question 11)." "A lambda is
held where it is written. A callee that receives it holds a function value,
not the capability". Recursion: "No new rule. […] 'Names known to hold a
lambda' now includes a name a lambda was moved into." Question 10:
"*Recommend* borrow, for bound operations too, so a callback can be called
twice." Question 11: "*Recommend* not in this version."

**5.1 `@value-semantics`, move-only values.** In the bullet "*Only
capabilities are move-only*", replace "and bound capability operations:
`console.write` taken as a value carries the authority of `console`, so it,
and a tuple or record that holds it, is move-only too." with:

> and bound capability operations: `console.write` taken as a value
> _carries the authority_ of `console`, so it, and a tuple that holds it, is
> move-only too, and so is a lambda that captures any of these (@lambdas).

In the same bullet, replace "Moving a field or tuple element of capability
type out of a local, including calling a bound operation held in a field,
moves the whole local: there are no partly moved values." with:

> Moving a field or tuple element of capability type out of a local moves
> the whole local: there are no partly moved values. Calling a function
> value that carries authority moves nothing: the call borrows it, wherever
> it is held, in a local, a tuple element of one or a parameter, so `let
> write = console.write` followed by `write("a")` and `write("b")` is
> allowed. Decided by the owner on 2026-12-19.

In the bullet "*Function values are data.*", replace "A function value that
is not bound to a capability --- a named function, a lambda (@lambdas), a
function-typed parameter or field ---" with "A function value that carries
no authority --- a named function, a lambda that captures no capability
(@lambdas), a function-typed parameter or field ---".

**5.2 `@lambdas`, capture.** In *Capture*, replace the bullet "A name that is
a capability, a bound capability operation, or a value that holds one,
cannot be captured (`BONE-TYPE-042`). […] which may stand for effects on its
caller's capabilities (@callbacks)." with:

> - A lambda may capture a capability, a bound operation or a value that
>   holds one, and then carries authority (@value-semantics). Capture uses
>   the value as `let copy = name` written just before the lambda would: it
>   moves it into the lambda, so a later use of the name is
>   `BONE-OWNERSHIP-001`, and capturing it from a `borrow` or `inout`
>   parameter, or capturing `Self` or a wrapper's source in an operation
>   (@capabilities), is `BONE-OWNERSHIP-006`. The one exception is a lambda
>   written as the argument for a `borrow` parameter: it borrows what it
>   captures for the call, as a bound operation written there borrows its
>   capability (@value-semantics), and it may capture a `borrow` parameter,
>   `Self` or the source.
> - A lambda's row is that of its body, with the effects on what it
>   captured named in the terms of the function that creates it, as a direct
>   call there would name them (@mutation): a lambda that captures `console`
>   and writes performs `console.write<console>`, one that captures a
>   `ReadOnlyFiles` restricted from a parameter `source` performs
>   `filesystem.read<source>`, and in an operation an effect on the source
>   or on `Self` is on `Self`.
> - A lambda's parameters and result cannot be or hold a capability or a
>   bound operation (`BONE-TYPE-042`).

Replace the first sentence of *Values*, "A lambda value is a function value
(@value-semantics): data that can be copied, stored in a record or tuple
field, passed and returned, and called any number of times.", with:

> A lambda that carries no authority is a function value (@value-semantics):
> data that can be copied, stored in a record or tuple field, passed and
> returned, and called any number of times. A lambda that carries authority
> is move-only, as a bound operation is: it can be held in a local or a
> tuple, moved, passed for a parameter whose type's row is an effect-row
> parameter (@callbacks), by value or `borrow`, and returned by a function
> that says what it derives from (@wrappers); every call of it borrows it.
> It is never given for any other function type, a parameter's, a field's
> or a local's declared type (`BONE-EFFECT-007`), and so never stored in a
> record or enum field. Decided by the owner on <date>.

**5.3 `@callbacks`.** After the paragraph that ends "is not given for it.
Decided by the owner on 2026-12-24.", insert:

> The row of a function type names no capability: an effect on a capability
> in it is `BONE-EFFECT-010`, except in the result type of a function that
> declares what its result derives from (@wrappers). So a function value
> whose effects are on a capability is given only for a type whose row is
> an effect-row parameter. So is a function value that carries authority
> (@value-semantics), whatever its row, `pure` included: given for any other
> function type it is `BONE-EFFECT-007`, since only the code that holds it
> keeps track of what it carries. Decided by the owner on <date>.

In the bullet *In the caller*, replace "a bound operation is passed as any
value is" with "a bound operation, or a lambda that carries authority, is
passed as any value is", and after "so a callback that the callee only calls
is declared `borrow`, and the caller keeps its capability." add "A lambda
written as the argument for a `borrow` parameter borrows what it captures
(@lambdas)."

Then the listing, caption "A lambda that captures a borrowed capability, for
a callback the callee only calls.":

```bone
module report

function each<effects E>(lines: List<Text>, write: borrow function(Text) -> () effects E) -> ()
effects { E }
{
    for line in lines {
        write(line)
    }
}

function indented(console: borrow capability Console, lines: List<Text>) -> ()
effects { console.write<console> }
{
    each(lines, function(line: Text) -> () { console.write("    " + line + "\n") })
    console.write("end\n")
}
```

**5.4 `@wrappers`, returning a function value.** After the paragraph that
ends "nor on one in a tuple that a call returns. Decided by the owner on
2026-12-23." (and before stage 4's *Minting and narrowing*, 2.1), insert:

> A function or operation may return a function value that carries
> authority (@value-semantics) in the same way: its result type is a
> function type, it declares `authority { result derives_from p }`, and the
> value it returns has the sources `p` alone (`BONE-AUTHORITY-001`). The row
> of the result type names the effects on `p`, on `Self` for `derives_from
> Self`, and on no other capability (`BONE-EFFECT-010`); a call names them
> in the caller's terms, as it does its own row (@rows), and its result
> carries authority. A function whose result is a function type and that
> has no `authority` clause returns a value that carries none: returning
> one that does is `BONE-AUTHORITY-001`. Taking an operation as a value, or
> capturing, from a `borrow` parameter is `BONE-OWNERSHIP-006` unless it is
> written as the argument for a `borrow` parameter, so the `p` of such a
> function is a by-value parameter. Decided by the owner on <date>.

Question 6.4 settles whether `Self` is allowed. Then the listing, caption "A
writer that keeps its prefix. `main`'s row shows what `say` does with
`console`.":

```bone
module prefixes

function prefixed(console: capability Console, prefix: Text) -> function(Text) -> () effects { console.write<console> }
authority { result derives_from console }
effects { pure }
{
    return function(line: Text) -> () { console.write(prefix + line + "\n") }
}

@entry
public function main(console: capability Console) -> () effects { console.write<console> } {
    let say = prefixed(console, "> ")
    say("one")
    say("two")
}
```

**5.5 `@mutation`, sources.** In the list of sources, after "a bound
operation has the sources of its capability;", insert "a lambda has the
sources of the values it captures (@lambdas);". Replace "a call of a
function that returns a capability without an `authority` clause has none"
with "a call of a function that returns a capability, or a function type,
without an `authority` clause has none". In the rules for places, after
"Its capabilities and its bound operations are compared apart.", insert "A
lambda that carries authority counts as a bound operation here."

**5.6 `@capabilities`, the source in an operation.** In *Inside an
operation*, after "but it cannot be moved (`BONE-OWNERSHIP-006`) or
returned.", insert:

> The source is used as `Self` is, as a `borrow` parameter: its operations
> can be called and it can be passed `borrow`, but moving it, returning it,
> taking its operation as a value other than for a `borrow` parameter, or
> capturing it other than in a lambda written for one is
> `BONE-OWNERSHIP-006`. Decided by the owner on <date>.

**5.7 `@recursion`.** In *Names known to hold a lambda*, replace "or when a
lambda captures it from a name known to hold a lambda: a capture is an
immutable copy (@lambdas), so it holds the same lambda." with:

> or when a `let` binds it to a name known to hold a lambda, or a lambda
> captures it from one: a `let` and a capture copy the value, or move it
> when it carries authority (@lambdas), so the name holds the same lambda.
> Decided by the owner on <date>.

**5.8 `@boundaries`.** In *What holding is*, replace "A lambda is part of
the declaration it is written in." with "A lambda is part of the declaration
it is written in, so what it captures is held there. A declaration that
receives it, as a callback or as the result of a call, holds a function
value, which holds nothing; the call that creates it holds the arguments it
is given (@callbacks, @wrappers)."

**5.9 `@not-part`.** Replace the row "Lambdas that capture capabilities
(deferred past v0.1)" and its reason with "Bound operations and lambdas
that carry authority in record and enum fields (not in this version)", "A
field's type cannot name the local the authority came from, so the checker
would lose it; such a value stays in locals, tuples, callbacks and results
that say what they derive from."

**5.10 Status tables.** `@lambdas`: replace "Capturing capabilities", "Not
supported (@not-part)" with "Capturing capabilities; returning a function
value that carries authority", Implemented when built. `@value-semantics`:
"Move-only capabilities and bound capability operations; no partial moves"
becomes "…; no partial moves; calls that borrow".

**5.11 Changes since v0.1:**

> - A bound operation given for a function type whose row is not an
>   effect-row parameter is `BONE-EFFECT-007`, even when its row is `pure`;
>   a program that passed one declares the parameter with `<effects E>`
>   (@callbacks).
> - A wrapper's source is used in its operations as `Self` is: moving or
>   returning it is `BONE-OWNERSHIP-006` (@capabilities).

**5.12 Grammar:** none; the `authority` rule already reads `"authority" "{"
"result" "derives_from" (NAME | "Self") "}"`, and what it may follow is
`BONE-PARSE-016`'s.

**5.13 Diagnostics.** At the name or value in question:

- `BONE-EFFECT-007` at the argument: `counter.next carries authority and is
  given for function(Int64) -> Int64 effects { pure }; declare the
  parameter with <effects E>`.
- `BONE-EFFECT-010` at the effect: `the row of a function type names no
  capability, but this one names console`.
- `BONE-OWNERSHIP-006` at the captured name: `a lambda cannot capture
  console, a borrow parameter, unless it is written as the argument for a
  borrow parameter`.
- `BONE-AUTHORITY-001` at the returned value: `the returned function value
  carries authority from console, which the authority clause does not name`.

## 6. Stage 6: measured impact

Measured with `bone` built from 837e33f0 on probe programs, and with a
throwaway build (in `/tmp`, not committed) that reports every bound
operation given for a closed row, run with `bone check` on every package
root and every `.bone` file of the repository.

- **Today:** capturing a capability is `BONE-TYPE-042` (`a lambda cannot
  capture a capability or a value that holds one`); an `authority` clause
  on a function whose result is a function type is `BONE-PARSE-016`
  (`return authority requires a direct capability result type`); a function
  type whose row names a capability parameter is `BONE-EFFECT-010` with the
  message `static authority is unavailable in callback function types`,
  which the specification never states (5.3 states it).
- **Question 10, calling borrows.** Calling a bound operation held in a
  local moves the local: `let w = console.write; w("x"); w("y")` is
  `BONE-OWNERSHIP-001` at the second call. The specification does not say
  so; it says "calling a bound operation held in a field moves the whole
  local". But calling one held in a tuple element does not move: `let t =
  (console.write, 1); t.0("a"); t.0("b")` runs and prints both. Two fixtures
  become accepted: `tests/programs/value_semantics_moves/bound_called_twice.bone`
  and `bound_in_loop.bone` (runs `bound_operation_called_twice` and
  `bound_operation_called_in_a_loop` of its `case.json`); they turn into
  runs that print.
- **Question 6.3, authority in closed rows.** Today a bound operation of a
  capability whose operation is `pure` may be given for a closed `pure`
  type, stored in a record field and copied: a probe builds an `Approver`
  from an `Authority`, stores `approver.allows` in a record, copies the
  record and calls both. That breaks the specification's own "a tuple or
  record that holds it is move-only". The throwaway check finds such a use
  in 5 places of 2 accepted fixtures,
  `tests/programs/bound_operation_values/main.bone:39, 45, 55` (`apply`,
  for recursion through operations taken as values) and
  `tests/programs/runtime_data_and_dispatch/main.bone:115, 117` (`invoke`),
  and in 4 places of rejected ones,
  `recursion_lambda_nodes_rejected/bound_interface.bone:21`,
  `bound_value.bone:18`, `wrapper_value.bone:15` and
  `callbacks_capabilities_rejected/rows.bone:77` (already `-007`; its
  message changes). Fix: `apply` and `invoke` take `<effects E>` and a
  `borrow` callback, which keeps each fixture's point (the naming edge is
  placed where the callback is chosen, @recursion). `compiler/`,
  `prelude/`, `examples/` and `experiments/`: none.
- **Question 6.5, the source.** In an operation, `let s = sink` moves the
  source for the rest of that call (`BONE-OWNERSHIP-001` at a later use),
  and an operation `unwrap() -> capability Console authority { result
  derives_from Self } { return sink }` hands out the source on every call: a
  probe takes two `Console`s from one wrapper. No program in the
  repository moves or returns its source (a scan of every wrapper's
  operations). One rejected fixture takes its source's operation as a
  value for a by-value parameter, `wrapper_value.bone:15`
  (`call(below.depth)`); with 6.3's fix the parameter is `borrow`, so it
  stays legal.
- **Fixtures whose expected output changes:** `session_lambdas/type_errors.bone:16`
  (`captured`, which captures a by-value `console`) is accepted, and its
  line of `type_errors.stderr` goes; line 22 (a lambda parameter of type
  `Console`) stays `BONE-TYPE-042`.
  `lambda_in_member_bodies_rejected/wrapper_capture.bone:7` (a `let`-bound
  lambda that captures the source) moves from `BONE-TYPE-042` to
  `BONE-OWNERSHIP-006`. `trait_self_type_rejected/holder.bone:19, 28`
  (lambda parameters) stay. With the fixtures of 6.3 and question 10, the
  six files of `tests/verdicts/` that quote them (`checks-corpus`,
  `-doubled`, `-quoted`, `-retyped`, `format-corpus`, `format-altered`)
  are regenerated.
- **The specification's listings and text:** `@recursion` writes
  `apply(counter.next, 3)` and `apply(below.depth)` without declaring
  `apply`; both stay right if `apply` is read as taking `<effects E>` and a
  `borrow` callback, which the paragraph can say.
- **Contracts:** a contract that passes a by-value capability parameter by
  value (`requires { take(approver) }`) does not move it for the body; the
  specification does not say how ownership treats contracts. 5.2 does not
  change it, so a lambda written in a contract captures as anywhere else;
  the gap is outside this stage and listed in section 11.
- **Back end:** none measured, since capture is rejected before lowering. A
  lambda's environment today holds data only; it gains capability objects,
  which are reference counted when the lambda is built, copied into a
  callee and dropped.
- **Prelude, host:** none. **`compiler/`:** no lambda captures a
  capability and no bound operation is given for a closed row, so nothing
  changes (section 12).

## 7. Stage 6: questions for the owner

1. **How far calling borrows (question 10).** Decided: "borrow, for bound
   operations too". The specification says calling a bound operation held
   in a field moves the whole local; the compiler moves for a local, not for
   a tuple element. Options: (a) every call of a function value that carries
   authority borrows it, wherever it is held (5.1); (b) only through a
   local or a `borrow` parameter, as the design writes, and a tuple element
   moves the tuple. *Recommend* (a): a call never moves the value it calls,
   which is already true of `console.write(…)` itself.
2. **A lambda written for a `borrow` parameter.** Capture moves, so a
   function that borrows `console`, which is most of `compiler/`, could
   never write `each(lines, function(line: Text) -> () {
   console.write(line) })`: capturing a `borrow` parameter is
   `BONE-OWNERSHIP-006`. Options: (a) a lambda written as the argument for a
   `borrow` parameter borrows what it captures (5.2), as stage 5's bound
   operation does; (b) no exception: such code passes `console.write` and
   writes the prefix in the callee. *Recommend* (a): the same exception, for
   the same reason, and the value cannot outlive the call (@callbacks).
3. **Authority in closed rows and fields.** Design 7 calls the lambda
   "move-only, like a bound operation", and question 11 keeps it out of
   fields. A lambda that captures a logical permission and calls only pure
   functions has a `pure` row, so by today's rule for bound operations it
   could be given for `function(Invoice) -> Invoice effects { pure }`,
   stored in a record and copied: any module could then approve invoices
   with it, long after, without holding the permission. Bound operations do
   this today (section 6). Options: (a) a function value that carries
   authority, bound operation or lambda, is given only for a type whose row
   is an effect-row parameter, kept in a local or tuple, or returned under
   `derives_from`; anything else is `BONE-EFFECT-007` whatever its row (5.2,
   5.3), which breaks 5 places in 2 accepted fixtures; (b) the same, keyed on
   sources: only a value whose sources are not empty, so a bound operation
   of `Counter {}` stays data (3 of the 5 places still break); (c) as
   today: a value whose row names no capability becomes data when given for
   a closed row, lambdas included, and the specification drops "or record"
   from "a tuple or record that holds it is move-only". *Recommend* (a): it
   makes "move-only" true by kind, needs no data flow, and turns question 11
   into a consequence; (c) lets a permission whose gate is a pure function
   be copied out of its boundary through a callback.
4. **Returning a function value.** The design: "returned when the function
   states `authority { result derives_from p }`, with the result type's row
   naming `p`". A lambda that captures a permission and calls pure functions
   names nothing. Options for the row: (a) it may name `p` and no other
   capability, and need not name any (5.4); (b) it must name `p`. For
   operations: (c) `derives_from Self` is allowed too, with `Self` in the
   row; (d) functions only. *Recommend* (a) and (c): the clause, not the
   row, is what makes the result carry authority, and an operation already
   returns capabilities under `derives_from Self`. Note that taking a bound
   operation or capturing from a `borrow` parameter, `Self` or the source
   moves nothing only as a `borrow` argument, so with question 5 an
   operation can return only a lambda that captures by-value data or
   something built from `Self`, such as a narrowed copy: `Self with { … }`
   is a new value it may capture.
5. **The mode of a wrapper's source in its operations.** `@capabilities`
   says the source is "in scope by its bare name, as parameters are", not in
   which mode; `Self` "cannot be moved (`BONE-OWNERSHIP-006`) or returned",
   yet the source, a part of `Self`, can be moved once per call and
   returned on every call (section 6). Capture makes the mode matter.
   Options: (a) the source is used as `Self` is, as a `borrow` parameter
   (5.6); (b) by value in each call, as today, stated. *Recommend* (a): a
   wrapper that returns its source on every call is a `share` for any
   capability, which nothing declared; no program in the repository does
   it.
6. **A lambda's parameters and result.** The design lets a lambda capture
   a capability and is silent on taking or returning one. Options: (a)
   still `BONE-TYPE-042` (5.2); (b) allowed. *Recommend* (a): a parameter's
   effects would be on the lambda's own parameter, which no row can name
   (`BONE-EFFECT-007`), and a result would need an `authority` clause, which
   a lambda cannot have (`BONE-PARSE-033`).
7. **Names known to hold a lambda.** The design adds "a name a lambda was
   moved into". Options: (a) any `let` from a name known to hold a lambda,
   copied or moved (5.7); (b) moved only. *Recommend* (a): a copy holds the
   same lambda, and the edge is then more precise for data lambdas too; no
   program loses an accepted cycle, since the edge set only shrinks.
8. **Where the fixtures of question 3 go.** Options: (a) rewrite `apply`
   and `invoke` with `<effects E>` and `borrow` (section 6); (b) move them
   to rejected programs. *Recommend* (a): what they test, recursion through
   operations taken as values and dispatch on the receiver, still holds.

Settled without a question: capturing a value that holds a capability
moves the whole value (no partial moves); a lambda created in a loop that
captures a capability from outside the loop moves it in the first
iteration, so the second is `BONE-OWNERSHIP-001`, as for `let`; a lambda
that captures a lambda that carries authority carries it too; in a callee, a
value of an open type is data, whatever it carries, as stage 5 decided.

## 8. Stage 7: `bone contracts --authority` and the guarantees

Decided (8): "`bone contracts --authority` prints, per capability: its
declaring module and source, the functions that mint or narrow it with their
`ensures`, the places the manifest allows and the modules that hold it: 'who
can reach refunds', without bodies." "`bone diff` reports […] a new minting
function. All feed the `authority:` summary." 5: "A wrapper of a narrowed
value narrows further; `bone contracts --authority` (section 8) shows the
chain." Section 9, the guarantees, quoted in 8.3.

**8.1 `@bone-contracts`, the authority view.** Before "=== One declaration
and what it depends on", insert a subsection:

> === Who can reach a capability <contracts-authority>
>
> `bone contracts --authority <package> [capability…]` prints, instead of
> the view, one entry per capability that a declaration of the program
> declares or holds (@boundaries), the prelude's among them, or per
> capability named, each named as a manifest line names it (@boundaries).
> Entries are in byte order of their names. Each entry is a line `capability
> NAME`, then these lines, indented by two spaces, each left out when it
> does not apply:
>
> - `declared in: module`, or `declared in: the prelude`;
> - `source: capability S` for a wrapper, `implements: I` for an
>   implementation, `implemented by: C, …` for an interface, and `data: f:
>   T, …` for a capability with data fields;
> - `boundary:` and each manifest line that names it, with its place
>   (`bone.package:3: confine Directory to app`), or `boundary: none` when
>   no line names it;
> - `held in:` the modules of every package of the program but the prelude
>   in which a declaration holds it, in byte order, each followed by the
>   number of its declarations that do, in parentheses;
> - `wrapped by: W, …`, the capabilities whose source has its type;
> - `minted by:` and `narrowed by:` (@wrappers), each followed by the
>   functions and operations that do so, in package and source order, each
>   shown as the contract view shows it, without its documentation and with
>   its name qualified, `module::name` or `module::Capability.operation`,
>   indented by four spaces.
>
> So the chain of wrappers reads both ways: a wrapper names its source, and
> the source names its wrappers. A name that names no capability of the
> program is reported as `bone show` reports a target that names nothing,
> with status 1 and no entries. `--authority` takes none of the other
> options (status 2). Decided by the owner on <date>.

Then the example, for a package `shop` with the listing of `@capabilities`
("A logical permission that carries data") as module `billing.approval`, a
module `billing.invoices` whose `approve` takes a `borrow capability
Approver`, an entry module `app` that takes an `Authority`, and the
manifest lines `confine Authority to app, billing.approval` and `confine
billing.approval::Approver to app, billing.invoices`:

```text
$ bone contracts --authority shop billing.approval::Approver
capability billing.approval::Approver
  declared in: billing.approval
  source: capability Authority
  data: limit: Int64
  boundary: bone.package:2: confine billing.approval::Approver to app, billing.invoices
  held in: app (1), billing.approval (4), billing.invoices (1)
  minted by:
    public function billing.approval::appoint(root: borrow capability Authority, limit: Int64) -> capability Approver
    authority { result derives_from root }
    effects { pure }
    ensures { result.limit == limit }
  narrowed by:
    function billing.approval::Approver.narrow(at_most: Int64) -> capability Approver
    authority { result derives_from Self }
    effects { pure }
    ensures { result.limit <= limit }
```

In the first paragraph of `@bone-contracts`, after "`--targets` precedes
every declaration with a comment …", nothing changes; in *Limits* nothing
changes.

**8.2 `@bone-diff`, minting and narrowing.** After the paragraph *Holding*,
insert:

> *Minting and narrowing.* A function or operation that mints or narrows a
> capability in the new version (@wrappers), and did not do the same in the
> old one, an added one included, gets a facet line `authority: mints C
> from S` (`S` the capability it derives from, or `nothing`) or
> `authority: narrows C`; one that did and no longer does, a removed one
> included, `authority: no longer mints C from S` or `authority: no longer
> narrows C`. For an operation the line names it after the label, as other
> facets do: `authority: narrow: narrows approval::Approver`. A changed
> `authority` clause is a facet of its own, `derives from was: p` and
> `derives from now: q`. The summary's `authority:` line counts the
> declarations that mint or narrow and did not: `…; 1 minting added`.
> Capabilities are named as in *Holding*. Decided by the owner on <date>.

**8.3 Guarantees.** Replace the bullets of "What the capability model
guarantees" with:

> - Code cannot perform a host operation without holding the capability for
>   it, and every capability that holds authority derives from what the
>   entry point or a test received: a host capability or an `Authority`.
> - Every public signature shows the effects a call may have, the
>   capability each one is performed on, and what a returned capability or
>   function value derives from (@wrappers). Pure code cannot log, read a
>   clock or consult configuration.
> - Imports grant names, never authority: importing a capability grants its
>   name and the reading of its data, not the power to build or copy one
>   (@capabilities). There is no hidden clock, locale, environment or global
>   state.
> - Contracts, including those of narrowings and mintings (@wrappers) and
>   those on capability operations, are checked on every call.
> - No declaration outside a capability's boundary holds it (@boundaries).
>   The compiler checks this for every path through the program, without
>   running it, and `bone contracts --authority` lists, per capability, where
>   it may be held, where it is, and what mints and narrows it
>   (@contracts-authority).
>
> It does not promise:
>
> - That code outside a boundary cannot _cause_ the capability's operations
>   to run: a holder may expose them through a wrapper, an interface, a
>   callback or a function value it returns, and the boundary makes the
>   holder's code the place to review.
> - More about the data on a capability than its contracts state: a
>   narrowing or minting with no `ensures` narrows nothing that is checked,
>   and `bone contracts --stats` names it (@empty-contracts).
> - Cumulative limits. Capabilities are immutable, so a limit holds per
>   call; a budget across calls is state, which belongs to a host
>   capability.
> - Anything about a permission typed as an interface: any capability can
>   implement one. A permission meant to be unforgeable is a concrete
>   capability with a source.
>
> Decided by the owner on 2026-12-19.

If stage 6 is not built when this lands, the words "or function value" and
"or a function value it returns" wait for it.

**8.4 Status table** of the chapter Contract tooling: a row "`bone contracts
--authority`; minting and narrowing in `bone diff`", Implemented when built.
**Changes since v0.1:** none.

## 9. Stage 7: measured impact

- **Programs, fixtures: none change.** `--authority` is a new option, and
  no fixture of `tests/diff_cli` adds, removes or changes a function that
  mints or narrows: the functions that give out a capability (`narrow` and
  `appoint` in `fields`, `appoint` in `authority`, `clock` in
  `reach/app/shapes.bone:38`) are the same in both versions.
- **`bone contracts --authority compiler`** would list 12 capabilities
  (`grep` over `compiler/`): the prelude's `Authority`, `Console`,
  `Directory`, `ErrorConsole` and `ReadDirectory`; `host::PackagePaths`,
  `host::ProbeModules`, `host::ProbeModule`; `main::HostOnlyEntry`,
  `main::NoProbeModules`, `main::WrittenPaths`; and `probes::LimitedModule`.
  `Configuration` is not listed, since nothing holds it. All seven lines of
  `compiler/bone.package` would appear under their capabilities, and
  `ReadDirectory`'s `held in:` would set the modules that hold it beside the
  eight its line allows, which is the question section 7 of
  [internal-authority-spec.md](internal-authority-spec.md) asked of the
  loader.
- **Today** `bone contracts --stats` writes to standard error and the view
  to standard output; `--authority` writes its entries to standard output.
- **A design error found on the way:** example (d) of the design confines
  `Authority` to `app, app.wiring`, but `billing.approval::appoint` takes a
  `borrow capability Authority`, so the example is `BONE-BOUNDARY-001`
  under the built rules. The example in 8.1 adds `billing.approval` to the
  line; the design is left as approved.

## 10. Stage 7: questions for the owner

1. **Which capabilities.** Options: (a) every capability a declaration of
   the program declares or holds, the prelude's and the dependencies'
   included (8.1); (b) only those the program declares. *Recommend* (a):
   "who can write files" is a question about `Directory`, which the
   prelude declares.
2. **Held by module or by declaration.** The design says "the modules that
   hold it". Options: (a) modules with a count (8.1); (b) every
   declaration; (c) modules, and declarations with a flag. *Recommend* (a):
   the manifest speaks in modules, and `bone diff`'s `holds` facets already
   name declarations.
3. **Naming capabilities on the command line.** Options: (a) optional
   names, as a manifest line writes them (8.1); (b) always the whole
   program. *Recommend* (a): "who can reach refunds" is one name.
4. **The `authority` clause in `bone diff`.** Today a changed clause shows
   only in the changed lines (section 3). Options: (a) a facet `derives
   from was:` / `now:` (8.2); (b) part of the signature facet; (c) nothing.
   *Recommend* (a): it is the line of the signature that says where a
   result's authority comes from, and the guarantees (8.3) promise that the
   signature shows it.
5. **Which changes count as minting.** The design says "a new minting
   function". Options: (a) added or newly minting, and newly narrowing, and
   the reverse as "no longer" (8.2); (b) only a new minting function.
   *Recommend* (a): a new narrowing without `ensures` widens as surely as a
   new minting, and removing one is a change a reviewer wants to see.

Settled without a question: the governing boundary lines at the head of a
view (@bone-contracts) are not printed by `--authority`, whose entries carry
them; a capability that no line names says `boundary: none`, since it may be
held anywhere; operations of the prelude's capabilities (`subdirectory`,
`read_only`, `share`) are not listed under `minted by` or `narrowed by`,
since the prelude is never shown.

## 11. Found on the way, not in these stages

- **The loader and wrappers of one source.** `compiler/load.bone` holds a
  `ReadDirectory` (all of `/` in the embedded host) and a `PackagePaths`,
  since dependencies are found by reading manifests and resolving their
  paths. A wrapper that reads only package directories would need both as
  sources, and a wrapper has one; a record of the two does not help (an
  operation is not called on a capability read from a field,
  `BONE-TYPE-015`), and stage 6 does not either (a data field cannot hold a
  function value that carries authority, `BONE-TYPE-042`). **Question
  11.1.** Options: (a) none of stages 4, 6 and 7 changes this; it is a later
  question, a row in `@later` ("Wrappers of several sources: a capability
  built from several capabilities, for code that needs them together, such
  as a loader that resolves and reads. Waits on a program the host's
  narrowing does not serve."); meanwhile the loader narrows each package's
  reads with the host's `subdirectory` (section 12); (b) a stage 8 now:
  `from a: capability A, b: capability B`, with the sources of `Self` all of
  them. *Recommend* (a): the host's `subdirectory` gives most of the
  benefit today, and several sources touch the representation, the
  sources rules and boundaries at once.
- **Ownership in contracts.** A contract that passes a by-value capability
  parameter by value does not move it for the body (probe: `requires {
  take(approver) }` and then `approver.allows(…)` in the body run). The
  specification does not say whether a contract may move; stage 6 adds
  nothing to it. A later rule: a predicate uses every value as `borrow`.
- **A bound operation in a record.** Covered by question 6.3: today a
  record holding a `pure` bound operation is copied, against the
  specification.

## 12. How `compiler/` uses the stages

Section 7 of [internal-authority-spec.md](internal-authority-spec.md) listed
"Probes: a wrapper of `ProbeModule` that carries `CallLimits` as data
(stage 3); then `trials` and `probe_inputs` take a function that runs one
probe, written in `evidence`, instead of the module (stage 6)". The first
half is built (`probes::LimitedModule`, fa4e2451).

- **Now, before stage 4:** `LimitedModule.narrow` gains `ensures {
  result.limits == to }` and `limited` gains `ensures { result.limits ==
  limits }`; the seed already knows data fields, so no seed update is
  needed. After stage 4, `bone contracts --stats compiler` names no
  narrowing.
- **Stage 6 does not give `trials` a function instead of the module.** A
  callback that performs `probe_modules.call<…>` must be an `<effects E>`
  parameter, since a closed row names no capability (5.3), and a function
  with an effect-row parameter cannot call itself by name
  (`BONE-TYPE-019`): `shrink_part` and `shrink_variant`
  (`compiler/trials.bone:496, 607`) and `value_of` and `nominal_of`
  (`compiler/probe_inputs.bone:770, 854`) are recursive. What gives the
  same review benefit today, with stages 1 and 3: a wrapper of
  `LimitedModule` declared in `probes`, whose one operation runs a probe or
  test export (`requires` the name to begin with `probe:`, `holds:` or
  `test:`), held by `trials`, `probe_inputs` and `behavior`; then `confine
  probes::LimitedModule to tools, evidence, probes`. Lifting
  `BONE-TYPE-019` for a call that passes its own `E` on unchanged would be
  a separate question.
- **Stage 6, otherwise:** the commands already take `console.write` and
  `errors.write` as callbacks (03d0d15e), and a callback inside its callee
  is data a lambda may already capture, so `compiler/` needs nothing from
  stage 6. `main.bone` could build prefixed writers with 5.4, which is
  style, not authority.
- **The loader, now:** `discover` and the reads of one package's files can
  take `source.subdirectory(directory)` instead of `source`, so only
  `gather` and `add_dependencies` hold the whole `ReadDirectory` (question
  11.1). Done on 2026-12-25: `discover` and `read_package` take the
  package's directory, which `gather`, `add_dependencies` and `load_files`
  make with `subdirectory`.
- **Stage 7:** `bone contracts --authority compiler ReadDirectory` answers
  which modules read files, and `Directory` which write them; worth a line
  in `compiler/README.md` once built.

## 13. Building it

Each stage: the text approved, then built in `compiler/`, corpus programs in
`tests/programs/` run by `bone` and again by `tests/programs/js_host.py`
where they run, `tests/verdicts/` regenerated, the specification PDF
rebuilt; `compiler/` uses a stage only after a seed update.

**Stage 4.** Files: a new `compiler/narrowing.bone` (about 120 lines) that
classifies a function or operation as minting, narrowing or neither, from
the resolved types of its result and of the parameter its clause names
(`Self` and implementations included), shared with stage 7;
`contract_vacuity.bone` (the rule of 2.2, operations examined for it, the
line instead of `no postcondition`); `contract_diff.bone` (the facet of 2.3
after `contract:`, the count in `summary`); `docs/specification.typ`.
Tests: `tests/contracts_cli` (a fixture with a narrowing and a minting with
and without `ensures`, an operation, an implementation's narrowing, a
private one under `--all`); `tests/diff_cli` (a pair: `ensures` removed,
`requires` removed, reworded, unchanged, an operation). Size: about 300
lines of compiler and 200 of tests, as the design says. Risk: low; the one
trap is comparing capability types by resolved declaration, not by the
name written (`Approver` imported against `approval::Approver`).

**Stage 6.** Files: `type_survey.bone` and `type_expressions.bone` (capture
of capabilities, the lambda's row in the creating function's terms, the
lambda's parameters and result still `-042`), `ownership.bone` (capture
moves; the `borrow`-argument exception; calls borrow, question 10; the
source as `borrow`, question 5), `type_authority.bone` (a lambda's sources;
returning a function value under `derives_from`; `-001`),
`type_effects.bone` (`effect_coercions`: `-007` for a value that carries
authority given for a closed row; `-010`'s exception for a result type;
substituting `p` in a result type's row at a call), `parse_declarations.bone`
(`-016` accepts a function type result), `type_rules.bone` (if the result's
function type is checked there), `recursion.bone` (5.7),
`type_boundaries.bone` (no rule; tests), `lower_body.bone`,
`wasm_emit_functions.bone`, `wasm_emit_moves.bone` (a lambda environment
that holds capability objects: counted when built, copied into a callee,
dropped); `docs/specification.typ`. Tests: the listings of 5.3 and 5.4 in
both hosts; capture by value then use (`-001`); capture of a `borrow`
parameter, of `Self` and of the source (`-006`) and their `borrow`-argument
forms; calling twice through a local, a tuple element and a `borrow`
parameter; a lambda in a loop; a returned bound operation and a returned
lambda, with a wrong clause (`-001`) and a row naming another capability
(`-010`); a pure-row lambda that captures a permission, given for a closed
row (`-007`); a boundary fixture where the lambda's creator holds the
capability and its callee does not; recursion through a moved lambda; the
fixtures of section 6. Size: 1,000 to 1,500 lines of compiler and 600 of
tests, as the design says. Risk: high in the back end (capability objects in
closures, reference counts on every path) and medium in `ownership.bone`,
whose exceptions now number three.

**Stage 7.** Files: `tools.bone` (the option and its usage), a new
`compiler/authority_view.bone` (about 300 lines: the entries of 8.1 from what
`type_boundaries.bone` collects per declaration, the manifest lines, and
`narrowing.bone`'s classification, with declarations printed by
`contract_view.bone`'s functions), `contract_diff.bone` (the facets of 8.2
and the count); `docs/specification.typ`. Tests: `tests/contracts_cli` (the
example of 8.1 as a package with a dependency, an interface with an
implementation, a capability no line names, a name that names nothing, the
option with another option); `tests/diff_cli` (a pair that adds a minting,
turns a narrowing into a minting and changes a clause). Size: 400 to 600
lines, as the design says. Risk: low to medium: the output is new surface,
and the holds per declaration must come from the same pass that checks
boundaries so the two never disagree.

**In parallel.** Stages 4 and 6 can run in parallel: 4 touches the tools,
6 the checker and the back end. They share `@wrappers` in the specification
(2.1 and 5.4 are adjacent paragraphs) and nothing in `compiler/`. Stage 7
comes after stage 4, whose classification and summary count it extends in
the same files, and can run in parallel with stage 6; the guarantees (8.3)
name returned function values, so whichever of 6 and 7 merges second
carries 8.3's final words. `compiler/`'s changes of section 12 wait for none
of them, except the use of `--authority`.
