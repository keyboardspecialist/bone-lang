# Specification text: internal authority, stages 3 and 5

Status: approved by the owner on 2026-12-23: the text of stages 3 and 5 and
every recommendation of sections 4 and 8. Written on 2026-12-23, it gives the
text of stage 3 (data on capabilities, `with` on a capability, `Self` as a
value: design 3.3, 4 and questions 8 and 9) and stage 5 (an effect-row
parameter carrying capability effects: design 7, first paragraph), the
codes, the questions the text must settle, the measured impact, a plan for
building each stage, and what section 7 of
[internal-authority-spec.md](internal-authority-spec.md) can do now. Stages
are those of [internal-authority.md](internal-authority.md), section 10.

Each rule says where it goes in `docs/specification.typ`: the section label
and the sentence it follows or replaces, quoted as the specification reads
on 2026-12-23 (stages 0 to 2 and their follow-ups are in it). "Decided"
quotes the design or its section 11, which the owner accepted on 2026-12-19.
Rules end "Decided by the owner on <date>." until they are approved. The
text assumes every recommendation of section 4 (stage 3) and section 8
(stage 5); each question says what changes if another option is chosen.

## 1. Codes

Codes are not reused after they are retired. `BONE-TYPE` ends at `044`,
`BONE-RESOLVE` at `015`. With the recommendations, neither stage needs a new
code; they widen the meanings below. Each change goes in `@codes`, and in
the table of `@diagnostics` where the code already has a row.

| Code | Stage | Meaning, changed |
| --- | --- | --- |
| `BONE-PARSE-019` | 3 | Adds: an operation without a body in a capability that has a source, implements an interface or has a data field (question 3.5). |
| `BONE-RESOLVE-003` | 3 | Adds: an operation's parameter with the name of its capability's source or of a data field (question 3.2). |
| `BONE-TYPE-011` | 3 | `with` on a capability is no longer one; `with` on a value that is not a record, a distinct or refined type over one, or a capability, or on a record that holds a capability or a function. |
| `BONE-TYPE-013` | 3 | Adds: a data field of a capability declared twice, or with the name of the source or of an operation; a capability literal or update with a data field that is unknown, missing, given twice or of the wrong type. |
| `BONE-TYPE-015` | 3 | Adds: a name after `.` on a capability that is neither a data field nor an operation, such as its source. |
| `BONE-TYPE-025` | 3 | Adds: assigning to a data field of a capability. |
| `BONE-TYPE-042` | 3 | Adds: a data field of a capability whose type is or holds a capability or a bound operation (question 3.4). |
| `BONE-AUTHORITY-002` | 3 | Adds: `with` on a capability outside the module that declares it. |
| `BONE-EFFECT-007` | 5 | No longer: a row argument whose effects are on capabilities the caller holds. Still: a function value given for a function type with a closed row whose effects depend on a capability, and, for an effect-row parameter, effects on the function value's own parameters (question 8.1). |
| `BONE-EFFECT-008` | 5 | Adds: an effect-row parameter in the type of an `inout` parameter (question 8.4). |

If question 3.2 is answered with the design's wording, `BONE-RESOLVE-016` is
new instead of the `BONE-RESOLVE-003` row; if question 3.4 is answered
with a code of its own, `BONE-TYPE-045` is new instead of the `-042` row.

## 2. Stage 3: data on capabilities, `with`, `Self` as a value

Decided (4): "Fields are declared before the operations, like a record's,
and hold data only: no capability, bound operation or function that
captures one (`BONE-TYPE-042`). The source stays separate (`from`)."
"Immutable. A field is set by the literal or by `with` (3.3), only in the
declaring module. Assigning one is `BONE-TYPE-025`." "Visible. Code that can
see the capability's type reads its fields, `refunds.limit`, through any
mode; a read copies data and moves nothing". "Inside an operation, fields
are in scope by name, as the source is". "A capability has no equality, as
now; its fields do." "Interfaces have no fields". "`bone contracts` shows
source, fields and operations with contracts." 3.1: "A capability with a
source or with fields (section 4) is not an interface, even with no
operations". Question 8: "bare names and `Self`, as operations already name
their source and `derives_from Self`." Question 9: no fields on interfaces.

The text of `with` that internal-authority-spec.md (section 3) approved is
revised below where the specification has changed or did not fit: the
bullet "The left side is used by value, like any operand" (added since)
contradicts "`x` is read, not moved"; `try` on a capability update needs
`BONE-FAIL-002`; `BONE-AUTHORITY-002`'s meaning in `@codes` names literals
only, so "already covers the update" no longer holds; `@mutation` needs the
sources of `Self`; and the listing named `Payments`, which no listing
declares. Its rule is otherwise unchanged.

**2.1 `@capabilities`, the declaration.** In "An effect row says what may
happen; a capability value says which authority enables it. A capability
declaration lists operations. Either none of them has a body or all of them
have one (`BONE-PARSE-019`):", replace "A capability declaration lists
operations." with:

> A capability declaration lists its data fields, if it has any, and then its
> operations.

**2.2 `@capabilities`, the interface.** Replace "A capability that has no
source, implements no interface and whose operations have no bodies is an
_interface_. Decided by the owner on 2026-12-23." with:

> A capability that has no source and no data field, implements no interface
> and whose operations have no bodies is an _interface_. Decided by the
> owner on 2026-12-23. Only an interface has operations without bodies: in a
> capability that has a source, implements an interface or has a data
> field, an operation without a body is `BONE-PARSE-019`. Decided by the owner
> on <date>.

**2.3 `@capabilities`, built from nothing.** In "A capability whose
operations are Bone code and that has no source holds no authority and is
built from nothing, `FixedClock {}`; its operations can reach no host
operation.", replace "is built from nothing, `FixedClock {}`" with "is built
from nothing but its data, `FixedClock {}`".

**2.4 `@capabilities`, data fields.** After the paragraph that ends "where
`stamps` is the dependency. Decided by the owner on 2026-12-23.", insert:

> *Data fields.* A capability may carry data in fields, declared like a
> record's, `limit: Int64`, before its operations; the source, if any, stays
> in its `from` clause and is not a field. A field's type is data: one that is
> or holds a capability or a bound operation is `BONE-TYPE-042`. Two fields
> of one name, or a field with the name of the source or of an operation,
> are `BONE-TYPE-013`.
>
> - *Building.* A capability literal gives its source, if any, and every
>   field, by name, as a record literal does (@records), in any order and
>   evaluated in the order written; a field that is missing, unknown, given
>   twice or of the wrong type is `BONE-TYPE-013`. `with` builds a copy with
>   other data (@record-update). Both are allowed only in the module that
>   declares the capability (`BONE-AUTHORITY-002`).
> - *Reading.* Code that can name the capability's type reads its fields,
>   `approver.limit`, whatever the mode of the value: a `borrow` parameter, a
>   local, `Self`. A read copies the data and moves nothing (@value-semantics),
>   so contracts in any module may state them: `requires { cents <=
>   approver.limit }`. A name after `.` that is neither a field nor an
>   operation of the capability, the source included, is `BONE-TYPE-015`. A
>   value of an interface type has no fields to read.
> - *Immutable.* A field never changes: assigning to one is `BONE-TYPE-025`
>   (@mutation). A capability with other data is a new capability, built
>   with `with`.
> - A capability is not matched by a pattern: a record pattern of a
>   capability type is `BONE-MATCH-001`. Capabilities have no equality, and
>   their fields compare as data (@equality).
>
> *Inside an operation.* In the body and the contracts of a capability's
> operations, its source and its fields are in scope by their bare names, as
> parameters are: `limit` is the receiver's `limit`. A parameter of an
> operation with the name of the source or of a field is `BONE-RESOLVE-003`;
> a `let` may hide either, as it may hide a parameter. `Self` is the
> capability the operation was called on, as a value: it is used as a
> `borrow` parameter of type `capability C` is, so its fields can be read
> (`Self.limit`), its operations called, and it can be passed `borrow` or be
> the left side of `with`, but it cannot be moved (`BONE-OWNERSHIP-006`) or
> returned. Its sources are the capability's source, and it has none in a
> capability without one (@mutation). An interface's operations have no body,
> so no `Self` value. Decided by the owner on <date>.

Then the listing, caption "A logical permission that carries data. Only
`approval` builds an `Approver` or copies one; any module reads its limit.":

```bone
module approval

public capability Approver from root: capability Authority {
    limit: Int64,

    function narrow(at_most: Int64) -> capability Approver
    authority { result derives_from Self }
    effects { pure }
    ensures { result.limit <= limit }
    {
        return Self with { limit = min(at_most, limit) }
    }
}

public function appoint(root: borrow capability Authority, limit: Int64) -> capability Approver
authority { result derives_from root }
effects { pure }
ensures { result.limit == limit }
{
    return Approver { root = root.share(), limit }
}

public function approve(approver: borrow capability Approver, cents: Int64) -> Bool
effects { pure }
requires { cents > 0 }
{
    return cents <= approver.limit
}

test "a narrowed approver approves less" (root: capability Authority) {
    let approver = appoint(root, 500)
    let small = approver.narrow(100)
    approve(approver, 300) && !approve(small, 300) && small.limit == 100
}
```

And, in another module, what is rejected:

```bone
module desk

use approval.Approver

function widen(approver: borrow capability Approver) -> capability Approver
authority { result derives_from approver }
effects { pure }
{
    return approver with { limit = 1_000_000 }
}
```

```text
desk.bone:9:12: error[BONE-AUTHORITY-002]: capability approval::Approver is built only in module approval; call a function of that module
```

The message is the literal's (@capabilities), located at the left side of
`with`.

**2.5 `@record-update`.** In the first bullet, replace "`BONE-TYPE-011`
otherwise" with "or of a capability type (below); `BONE-TYPE-011`
otherwise". After that bullet, insert:

> - *On a capability.* In the module that declares a capability `C`,
>   `x with { f = e, … }` where `x` has type `capability C` builds a new `C`
>   with the same source and the named data fields changed. The braces name
>   data fields only: the source or an unknown name is `BONE-TYPE-013`. `x`
>   is read, not moved, so it may be a `borrow` parameter or `Self`, and it
>   can be used afterwards. The result has the sources of `x` (@mutation), so
>   an operation that returns `Self with { … }` declares `derives_from Self`.
>   In any other module the update is `BONE-AUTHORITY-002`, as a literal is
>   (@capabilities). An update of a capability cannot fail, so `try` on one is
>   `BONE-FAIL-002`. Decided by the owner on 2026-12-19.

In the bullet that begins "The left side is evaluated first", replace "The
left side is used by value, like any operand." with "The left side is used
by value, like any operand, except a capability, which is read (above)."

**2.6 `@value-semantics`.** In the bullet "*Only capabilities are
move-only*", after "Reading a data field before that copies it and moves
nothing.", insert "So does reading a data field of a capability
(@capabilities), whatever the capability's mode."

**2.7 `@mutation`.** After "so is a place that ends in `.value`
(@distinct).", insert "A data field of a capability is not part of a place:
`approver.limit = 0` is `BONE-TYPE-025`, even when `approver` is a `var`
local; `approver = approver with { limit = 0 }`, in the declaring module,
replaces the whole capability under the rules below."

In the list of sources, replace "a capability built from nothing,
`FixedClock {}`, has none, and a wrapper has the sources of the capability
it is built from (@wrappers);" with:

> - a capability built from nothing, `FixedClock {}`, has none, and a wrapper
>   has the sources of the capability it is built from (@wrappers); `x with {
>   … }` on a capability has the sources of `x`, and `Self` in an operation
>   those of the capability's source, or none when it has no source
>   (@capabilities);

**2.8 `@equality`.** After "Capabilities and function values have no
equality.", insert "The data fields of a capability are data and have the
equality of their types."

**2.9 `@wasm`, the bullet *Capabilities*.** Replace "A capability value is a
two-word object: the capability it was built as, and its payload, which is
the host's handle, the wrapper's source or nothing." with:

> A capability value is an object of two words followed by its data fields:
> the capability it was built as, its payload, which is the host's handle,
> the wrapper's source or nothing, and then one word per data field, in
> declaration order, as a record holds its fields.

`docs/wasm-backend.md` changes the row `capability` of its table of
representations the same way. The host never sees a field (the prelude's
capabilities have none), so the module interface stays version 3.

**2.10 `@bone-contracts`.** After "refined types with their predicates.",
insert "A capability is shown with its interface, its source, its data
fields and its operations." In `@bone-diff`, replace "type shape (fields,
variants, representation, predicate)" with "type shape (fields, a
capability's data fields among them, variants, representation, predicate)".

**2.11 Grammar.** Replace the rule `capability` with:

```text
capability      := "capability" NAME (":" NAME)? ("from" NAME ":" "capability" NAME)?
                   "{" field_list? (member authority? effects contract* (measure? block)?)* "}"
                                         (all operations have a block, or none)
```

and in the expression rules, after `"old" "(" expression ")" | "result"`,
add `| "Self"`. In the notes, after "`result` is valid only in `ensures`",
add ", and `Self` as a value only in the body and contracts of an operation
with a body".

**2.12 Guarantees.** Replace "Imports grant names, never authority:
importing a capability grants its name, not the power to build one
(@capabilities)." with "Imports grant names, never authority: importing a
capability grants its name and the reading of its data, not the power to
build or copy one (@capabilities)."

**2.13 Status table** of the chapter: a row "Data fields on capabilities;
`with` on a capability; `Self` as a value", Implemented when built.
**Changes since v0.1:** none; no program written for v0.1 has a capability
field or `Self` as a value, and the only code that moves is question 3.5's.

**2.14 Diagnostics.** At the name in question; messages in the words of the
specification:

- `BONE-TYPE-042` at the field's type: `a data field of a capability holds
  data only, not capability Console`.
- `BONE-TYPE-013` at the second name: `Approver already has a data field
  limit`; `… a source named root`; `… an operation named narrow`. In a
  literal: `the literal of Approver gives no limit`.
- `BONE-TYPE-015` at the name: `capability approval::Approver has no data
  field or operation root`.
- `BONE-TYPE-025` at the place: `a data field of a capability cannot be
  assigned; build a new one with 'with' in module approval`.
- `BONE-RESOLVE-003` at the parameter: `parameter limit has the name of a
  data field of Approver`.
- `BONE-PARSE-019` at the operation: `an operation of a capability with a
  source, an interface or a data field has a body`.

## 3. Stage 3: measured impact

Measured with `bone` built from 8f78629e (`build/bone check` on probe
programs, `grep` over the repository).

- **Accepted programs: none change.** A data field in a capability is
  `BONE-PARSE-001` today (`expected 'function'; found identifier`), `Self`
  as a value is `BONE-RESOLVE-002`, and `with` on a capability is
  `BONE-TYPE-011`; no program in `compiler/`, `prelude/`, `examples/`,
  `experiments/`, `tests/` or the specification's listings has one. No
  fixture expects `BONE-TYPE-011` on a capability.
- **Fixtures whose expected output changes:**
  `tests/programs/syntax_contracts/rejected.bone` lines 38 and 43 write
  `capability Files { operation read() -> Int64 }`; `operation` is then read
  as a field's name, so the error stays `BONE-PARSE-001` at 38:20 and 43:20
  with the message `expected ':'`. Under question 3.5 (a),
  `syntax_declarations/rejected.bone:39` and
  `session_capability_interfaces/parse_errors.bone:17` move from
  `BONE-PARSE-001` to `BONE-PARSE-019`. Each also changes the seven files of
  `tests/verdicts/` that quote them (`checks-corpus`, `-quoted`, `-retyped`,
  `-doubled`, `-unimported`, `format-corpus`, `format-altered`).
- **Rules the compiler enforces that the specification does not state,**
  which this text states: a parameter with the source's name is
  `BONE-RESOLVE-003` today (`duplicate name in the same lexical scope`); an
  operation without a body in a wrapper or an implementation is
  `BONE-PARSE-001`; reading the source from outside, `wrapper.clock`, is
  `BONE-TYPE-015` (`capability has no operation with this name`); a record
  pattern of a capability type is `BONE-MATCH-001`. Reading an unknown field
  of a record is `BONE-TYPE-021` with the message `no trait method candidate
  for receiver type`, which the specification gives no code; that is outside
  these stages and is left as it is.
- **Prelude and host:** none. The prelude's capabilities have no fields; the
  host passes and checks handles only.
- **`compiler/`:** no change needed. It can use data on capabilities after a
  seed update (section 7).

## 4. Stage 3: questions for the owner

1. **What `Self` may do as a value.** Question 8 decided "bare names and
   `Self`" but not how far `Self` goes. Options: (a) `Self` is the receiver,
   used as a `borrow` parameter of type `capability C` is: fields read,
   operations called, passed `borrow`, the left side of `with`; (b) only
   `Self with { … }` and `Self.f`. *Recommend* (a): one rule, the mode
   `borrow` that the specification already defines, and `Self.narrow(…)`
   calls an operation of the same capability with the recursion rules as
   they are (`Self` is a part of `Self`, not a strict one, so a cycle needs a
   measure). With (b), 2.4's sentence on `Self` lists the two forms and
   anything else is `BONE-RESOLVE-002`.
2. **A parameter with a field's name.** The design: "a parameter with a
   field's name is `BONE-RESOLVE-016` (proposed; open question 8)". The
   compiler already reports a parameter with the source's name as
   `BONE-RESOLVE-003`, two bindings of one name in one scope, which the
   specification never says. Options: (a) fields and the source are bindings
   of the operation's scope, and a parameter that repeats one is
   `BONE-RESOLVE-003`, stated now for both; (b) a new `BONE-RESOLVE-016` for
   fields, and the source left as it is; (c) `-016` for both. *Recommend*
   (a): no new code, and the reason, one name bound twice, is the code's
   meaning.
3. **A field with the name of the source or of an operation.** `x.limit`
   could then mean the field or the operation taken as a value. Options: (a)
   `BONE-TYPE-013`, as a field declared twice; (b) allowed, the field wins.
   *Recommend* (a).
4. **The code for a field that holds a capability.** The design names
   `BONE-TYPE-042`, today "A lambda that captures, takes or returns a
   capability, a bound operation, or a value that holds one". Options: (a)
   widen `-042` to "a value that must be data and is or holds a capability
   or a bound operation: a lambda's capture, parameter or result, a
   capability's data field"; (b) a new `BONE-TYPE-045`. *Recommend* (a), as
   the design decided: one meaning, data only, and stage 6 narrows its lambda
   part without retiring the code.
5. **Operations without bodies outside interfaces.** The design says
   "Interfaces have no fields (`BONE-PARSE-019`)". By 3.1 a capability with a
   field is not an interface, so the error is really "an operation without a
   body in a capability that is not an interface", which the compiler
   reports for a wrapper as `BONE-PARSE-001` and the specification does not
   state. Options: (a) one rule for source, interface and field, as
   `BONE-PARSE-019`, the code of "either none of them has a body or all of
   them have one"; (b) one rule, kept as `BONE-PARSE-001`; (c) `-019` for
   fields only. *Recommend* (a); it moves two fixtures (section 3).
6. **The order of fields and operations.** The design: fields "are declared
   before the operations". Options: (a) fields first, a field after an
   operation is `BONE-PARSE-001`; (b) any order. *Recommend* (a), as decided;
   the formatter writes one field per line, each with its comma, and a blank
   line before the first operation.
7. **`bone diff` on a capability's fields.** The design is silent;
   `bone diff` reports a record's fields as its type shape. Options: (a)
   data fields added, removed or retyped are type shape, as a record's;
   (b) nothing until stage 4. *Recommend* (a): a field's type is part of the
   contract every reader of `approver.limit` relies on.

Settled without a question: fields are read wherever the type can be named,
with no private fields, as decided; the source is not a field anywhere
(`BONE-TYPE-015`); a field is not a place (`BONE-TYPE-025`); a record
pattern does not match a capability (`BONE-MATCH-001`, today's behavior); a
capability with fields and no source is "built from nothing but its data"
and is not supplied to an entry point (`BONE-RUN-003`, as now); a capability
with fields and no operation is not an interface and is built like any
other (`Token { serial = 3 }`).

## 5. Stage 5: an effect-row parameter carrying capability effects

Decided (7): "`<effects E>` may carry capability effects. At a call `E` is
inferred in the caller's terms (`console.write<console>`), so the caller's
row shows them; inside the callee `E` stays opaque. Nothing else about rows
changes." "A callee that receives it holds a function value, not the
capability: the authority it can use is the code the holder wrote, as with a
wrapper." Recursion: "An open callback with capability effects is still
placed where it is chosen."

**5.1 `@rows`.** Replace "A call performs the callee's row with its
capability parameters replaced by the actual arguments." with:

> A call performs the callee's row with its capability parameters replaced
> by the actual arguments, and its effect-row parameter by the effects the
> call infers for it (@callbacks).

**5.2 `@callbacks`.** Replace the paragraph "The row parameter can carry
`panic`, `diverge` and `fails<E>`; a call through a callback with an open row
is written without `try` (Chapter 7). It does not carry capability effects: a
callback cannot use a capability (@not-part). A lambda cannot capture a
capability, so it cannot use one either (@lambdas)." with:

> The row parameter can carry every effect: `panic`, `diverge`, `fails<E>`
> and effects on capabilities. A call through a callback with an open row is
> written without `try` (Chapter 7). A call infers `E` in the caller's terms:
> for each function value it passes for a parameter whose type's row is `E`,
> the effects a direct call of that value would perform in the caller. So
> `each(lines, console.write)` infers `console.write<console>`, which the
> caller's row must contain (`BONE-EFFECT-002`), and `each(lines,
> files.read)` where `files` is a `ReadOnlyFiles` restricted from a
> parameter `source` infers `filesystem.read<source>` (@mutation). Inside
> the callee `E` names no capability: the callee performs `E` when it calls
> the callback and knows nothing more about it. A function value whose
> effects are on its own parameters, such as a function given for
> `function(borrow capability Console, Text) -> () effects E`, has effects
> the caller cannot name, and is `BONE-EFFECT-007`.
>
> - *Inside the callee* a value whose type's row is `E` is a function value
>   (@value-semantics): it may be copied and called any number of times. It
>   cannot leave the call: `E` occurs in no result type, no type argument
>   and no field, and not in the type of an `inout` parameter
>   (`BONE-EFFECT-008`), whose value is written back to the caller.
> - *In the caller* a bound operation is passed as any value is: for a
>   by-value parameter it moves its capability, and for a `borrow`
>   parameter it borrows it for the call (@value-semantics), so a callback
>   that the callee only calls is declared `borrow`, and the caller keeps its
>   capability.
> - *Boundaries.* A function type holds nothing (@boundaries): a callee
>   given `console.write` does not hold `Console`, and the caller, which
>   wrote the bound operation, does.
>
> Decided by the owner on <date>.

Then the listing, caption "A callback that writes. `each` is written once,
for any effects; `main`'s row shows what it does with `console`.":

```bone
module lines

function each<effects E>(lines: List<Text>, write: borrow function(Text) -> () effects E) -> ()
effects { E }
{
    for line in lines {
        write(line + "\n")
    }
}

@entry
public function main(console: capability Console) -> () effects { console.write<console> } {
    each(["one", "two"], console.write)
    console.write("done\n")
}
```

**5.3 `@value-semantics`.** In the bullet "*Only capabilities are
move-only*", after "Using a move-only value by value moves it out of its
local, and any later use of that local is an error (`BONE-OWNERSHIP-001`).",
insert:

> Taking an operation as a value uses its capability by value, so `let write
> = console.write` moves `console`, and taking it from a `borrow` or
> `inout` parameter is `BONE-OWNERSHIP-006`. The one exception is a bound
> operation written as the argument for a `borrow` parameter: it borrows its
> capability for the call, as passing the capability `borrow` would, and the
> capability may be a `borrow` parameter itself.

**5.4 `@lambdas`.** In the bullet on capture, replace "A lambda therefore
performs no capability effects, and its row holds only `panic`, `diverge`,
`fails<E>` and the effect-row parameter of the function around it." with "A
lambda therefore performs no capability effect of its own: its row holds
only `panic`, `diverge`, `fails<E>` and the effect-row parameter of the
function around it, which may stand for effects on its caller's
capabilities (@callbacks)."

**5.5 `@prelude`.** In the listing, the callback parameters of `map`,
`filter`, `fold` and `sort_by` become `borrow`: `transform: borrow
function(T) -> U effects E`, `keep: borrow function(T) -> Bool effects E`,
`combine: borrow function(A, T) -> A effects E`, `before: borrow function(T,
T) -> Bool effects E`. For data `borrow` is by value, so no call changes;
`filter(entries, permission.allows)` keeps `permission` (question 8.3).

**5.6 `@not-part`.** Replace the row "Callbacks and lambdas that use
capabilities (deferred past v0.1)" and its reason with: "Lambdas that
capture capabilities (deferred past v0.1)", "Capturing a capability needs
the authority check to follow it into a function value. Revisited after
v0.1."

**5.7 Guarantees.** In the last bullet, replace "a holder may expose them
through a wrapper or an interface" with "a holder may expose them through a
wrapper, an interface or a callback".

**5.8 Status table** of the chapter: replace the row "Row parameter carrying
capability effects; callbacks that use capabilities", "Deferred past v0.1
(@not-part)" with "Row parameter carrying capability effects; bound
operations as callbacks", Implemented when built. **Changes since v0.1:**
"An effect-row parameter may not occur in the type of an `inout` parameter
(`BONE-EFFECT-008`); a program that passed a callback `inout` to a function
with `<effects E>` returns it instead (@callbacks)."

**5.9 Diagnostics.** One per argument:

- `BONE-EFFECT-007` at the argument: `log performs console.write<c> on its
  own parameter c, which E cannot name`.
- `BONE-EFFECT-008` at the type: `an effect-row parameter cannot occur in
  the type of an inout parameter`.

## 6. Stage 5: measured impact

- **Accepted programs: none change.** Every program that passes a function
  value with capability effects for an effect-row parameter is rejected
  today. One fixture tests it: `tests/programs/effects_rejected/main.bone:43`,
  `apply(1, clock.read)` with `clock` a by-value parameter, now accepted (it
  moves `clock`, and `dependent` declares `clock.read<clock>`); the two
  `BONE-EFFECT-007` lines of `default.stderr` and their four lines in
  `tests/verdicts/checks-corpus.txt` go. Today the compiler reports two
  diagnostics there, with messages the specification does not use
  ("authority-independent closed sets", "a closed callback type", though the
  type is open); 5.9 is one.
- **`inout` with `E`:** no program in the repository has an `inout`
  parameter whose type has an effect-row parameter (grep for `inout
  function` and `inout (function`: one hit, `compiler/behavior.bone:364`,
  a list of functions, not a row parameter). Without the rule, `function
  swap<effects E>(f: inout function(Text) -> () effects E, g: function(Text)
  -> () effects E)` checks today and, given `console.write` and
  `errors.write`, would write `errors.write` back into a local the caller
  charges as `console.write<console>`.
- **Ownership, measured:** `let w = console.write` moves `console`
  (`BONE-OWNERSHIP-001` at a later use), and from a `borrow` parameter it is
  `BONE-OWNERSHIP-006`, which the specification does not quite say; 5.3 says
  it. A `borrow` parameter of function type checks today. Calling a bound
  operation held in a local moves the local (`w("x")` twice is
  `BONE-OWNERSHIP-001`), which the specification does not say either;
  question 10 of the design decided that calling borrows, and that is stage
  6. A callback inside its callee is already copyable and callable twice.
- **Back end:** none expected. A bound operation as a function value, of a
  host capability (`let w = console.write; w(…)`) and of a Bone capability
  passed to a `borrow` callback, already runs (probe run through `build/bone
  run`, printing `3`).
- **Recursion:** no change: edges do not depend on rows, and passing an
  operation taken as a value already adds the naming edge.
- **Prelude:** four signatures (5.5). **`compiler/`, `examples/`:** no
  function with an effect-row parameter, so nothing changes; 31 files in
  `tests/programs/` use one, none with capability effects.

## 7. How `compiler/` uses the stages, and section 7 of the first document

**Now, without stage 3 or 5.** The seed was updated after stage 2
(06c7abd2), so it knows `Authority`, and `ir.bone`'s enum is already
`IrAuthority`.

- **`Authority` in both entry points: can be done now.** `bone run` supplies
  it to `compiler/main.bone` with no option, so `scripts/update-seed.sh` is
  unchanged. For the embedded compiler, `src/wasm_cli.c` passes one handle
  per capability parameter, by position (line 940), and checks a handle's
  capability only when a host operation is called on it; `share` is
  compiled into the module. So `root: capability Authority` appended after
  the existing capability parameters, before `paths`, needs no C change and
  keeps the roots at handles 1 to 3 (line 1459). A test of the embedded
  host proves it. Add `confine Authority to main`.
- **`HostOnlyEntry`: can be done now.** The `Bool` is shallow:
  `wasm_build.bone:89` passes `arguments[0] == "--build-embedded"` to
  `build_module(ir, embedded)` in `wasm_emit.bone:821`, which uses it once
  (line 833). `Option<capability HostOnlyEntry>` is not a type (type
  arguments are data, `BONE-TYPE-032`), so it becomes two functions,
  `build_module(ir)` and `build_host_only_module(ir, permission: borrow
  capability HostOnlyEntry)`, the permission minted in `main` only for
  `--build-embedded` and confined to `main`, `wasm_build`, `wasm_emit`.
- **`FileChanges`: the language is ready; it waits for the output wrapper.**
  The `@@ write`, `create`, `remove` and `commit` records are texts built by
  pure functions (`patch.bone:762`, `merge.bone:939` to `1197`) and printed
  through `Console` by `tools`. A permission parameter on a function that
  builds a text gates nothing, since any module can build the same text. It
  gates the change once the records are written by one operation of the
  wrapper of `Console` (row "Output", which needs only stage 1 and is not
  built), and that operation takes the `FileChanges`. So `FileChanges` is
  done with that wrapper, one piece of work.

**After stage 3** (a seed update first): the loader's wrapper of
`ReadDirectory` with the package directories as data, and the probe wrapper
carrying `CallLimits`, each narrowed with `Self with { … }`. The loader's
wrapper was not built, decided by the owner on 2026-12-24: a wrapper has one
source, `prelude` and `package_paths` must still reach `load` through `report`,
`tools`, `contract_view`, `patch`, `merge` and `wasm_build`, and the dependency
directories are known only after `load` reads the manifests, so a wrapper
could not narrow anything. It waits until a wrapper can carry more than one
capability. Meanwhile, done on 2026-12-25, the loader reads each package's
files through the host's `subdirectory` of that package's directory
([internal-authority-spec-4-6-7.md](internal-authority-spec-4-6-7.md),
section 12). **After stage
5:** the helpers of `report.bone` and `wasm_build.bone` that take `console`
or `errors` only to write (ten `borrow` parameters of `Console` and
`ErrorConsole` across `main`, `report`, `tools`, `wasm_build`) can take
`console.write` as a `borrow` callback instead, so they no longer hold
`Console`.

## 8. Stage 5: questions for the owner

1. **Effects on the callback's own parameters.** A function `log(c: borrow
   capability Console, line: Text)` given for `function(borrow capability
   Console, Text) -> () effects E` performs `console.write<c>`, on whatever
   the callee passes it; the design says `E` is "in the caller's terms",
   and the caller has no name for that. Options: (a) `BONE-EFFECT-007`, as
   today; (b) allowed, with `E` naming the callee's argument, which makes `E`
   no longer opaque. *Recommend* (a); the callee that passes the capability
   can call the operation itself.
2. **A bound operation of a borrowed capability.** Taking an operation as a
   value moves its capability, and from a `borrow` parameter it is
   `BONE-OWNERSHIP-006`, so without a rule a function that borrows `console`
   cannot pass `console.write` at all, which is most of the compiler's use.
   Options: (a) a bound operation written as the argument for a `borrow`
   parameter borrows its capability (5.3); the signature says which
   callbacks are lent; (b) every function value given for an open callback
   lends, whatever the parameter's mode; (c) no rule: only a capability held
   by value can be passed, and it is spent. *Recommend* (a): it is what
   `borrow` already means for a capability, applies to closed callbacks too,
   and adds no exception keyed on rows.
3. **The prelude's callbacks.** With (a) of question 2, `map`, `filter`,
   `fold` and `sort_by` take their callbacks by value, so `filter(entries,
   permission.allows)` would spend `permission`. Options: (a) make the four
   parameters `borrow` (5.5); (b) leave them. *Recommend* (a): for data
   nothing changes, and no generic function is a value whose type could
   differ.
4. **`E` in the type of an `inout` parameter.** Written back, such a value
   could replace the caller's bound operation with another of the same
   type, under a row the caller no longer tracks (section 6). Options: (a)
   `BONE-EFFECT-008`, as for a result type, since the value is a result too;
   (b) only an argument that holds a bound operation is rejected. *Recommend*
   (a): one rule, and nothing in the repository breaks.
5. **A callback inside its callee.** The design: "inside the callee `E`
   stays opaque". Options: (a) a value of an open type is a function value,
   copied and called freely (5.2), since it cannot leave the call; (b) it is
   move-only when `E` may carry a capability effect. *Recommend* (a): what
   the compiler does today, and with question 4 the value cannot outlive the
   call.

Settled without a question: one `BONE-EFFECT-007` per argument; a bound
operation of a capability whose sources are not known cannot be taken as a
value (`BONE-TYPE-015`, as now), so no inferred `E` names unknown sources;
two callbacks for one `E` infer the union of their effects, as now.

## 9. Building it

Each stage: the text approved, then built in `compiler/`, corpus programs
in `tests/programs/` run by `bone` and again by `tests/programs/js_host.py`,
`tests/verdicts/` regenerated, the specification PDF rebuilt; `compiler/`
uses the stage only after a seed update.

**Stage 3.** Files: `syntax.bone` (fields on `capability_item`, `Self` as an
expression), `parse_declarations.bone` (fields before operations, question
3.5's rule), `parse_expressions.bone` (`Self`), `resolver.bone` and
`resolve_bodies.bone` (fields and source as bindings, `-003`),
`type_rules.bone` (`is_interface`), `typecheck.bone`, `type_calls.bone`
(literal with fields, `capability_construction`), `type_expressions.bone`
(field reads, `with`, `Self`), `ownership.bone` (a read moves nothing; `with`
reads its left side; `Self` as `borrow`), `type_authority.bone` (sources of
`with` and `Self`), `type_boundaries.bone` (nothing new expected; a test),
`ir.bone`, `lower.bone`, `lower_body.bone`, `wasm_emit_data.bone`,
`wasm_emit_values.bone`, `wasm_emit_record.bone` (the object's layout, field
reads, the copy for `with`, dropping fields when the capability is freed),
`format.bone`, `contract_view.bone`, `contract_diff.bone` (fields as type
shape); `docs/wasm-backend.md`; `docs/specification.typ`. Tests: the
listing of 2.4 as a corpus program run in both hosts; every rejected form of
2.14; a wrapper over a host capability with fields (a `Directory` wrapper
limited to a prefix); `with` in a contract; `tests/contracts_cli` and
`tests/diff_cli` for fields; `tests/formatter_cli`. Size: about 1,000 to
1,500 lines of compiler and 600 of tests, less than the design's 1,200 to
2,000 because the literal, `with` and the sources already exist. Risk: high
in the back end, as the design says: every capability value's layout
changes and the reference counting of the payload gains fields; medium
elsewhere.

**Stage 5.** Files: `type_effects.bone` (`call_row`: an atom on the
callback's capability becomes the caller's, as for a direct call, and
`BONE-EFFECT-007` only for the callback's own parameters, once;
`effect_coercions`; `-008` for `inout`), `ownership.bone` (the `borrow`
exception, near line 752), `type_calls.bone` (if the bound operation's
receiver must be recorded as borrowed), `prelude/prelude.bone` (four
signatures), `docs/specification.typ`. Back end, recursion, tools: none
expected. Tests: the listing of 5.2 in both hosts; a Bone wrapper's
operation and a logical permission's operation as callbacks; a borrowed
capability's operation passed twice; `inout` rejected; question 1's case
rejected; `effects_rejected` rerun. Size: about 250 to 400 lines of compiler
and 250 of tests, under the design's 400 to 600, since inference already
follows callbacks. Risk: medium: the soundness of `E` rests on 5.2's "cannot
leave the call", which question 4 completes.

**In parallel: yes.** They share `ownership.bone` (different rules: a field
read and `Self` against a bound operation as a `borrow` argument), the bullet
of `@value-semantics` and the table of `@codes`; each is a small conflict.
Build them in two worktrees and merge stage 5 first, as it is smaller.
`compiler/`'s use of either waits for its seed update; the `Authority`,
`HostOnlyEntry` and output-wrapper work of section 7 waits for neither.
