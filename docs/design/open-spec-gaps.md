# Design: what the specification leaves open before B is the only front end

Status: decided by the owner on 2026-12-20: every recommendation accepted, the variant constructor as a value made an error (section 6) included. Landed on 2026-12-20, after stage 2: the specification states the rules of sections 3.1 to 3.4, 3.6, 4, 5 and 6; both front ends, the recordings and the corpus follow them; B's back end runs generic refined types (7); and the code table (8) lists every code, the runtime codes included. Two follow-ups landed with them: a syntax-error region begins only at a declaration word in column 1 (decided by the owner on 2026-12-20), and `BONE-FMT-002` and the `break` case of `BONE-RESOLVE-012`, which nothing reached, are gone. The items marked for stage 6 (ownership, follow-on type errors) landed with it, in B only; section 11 lists what it turned up, decided and landed on 2026-12-21.

Stage 1 of [retire-c-front-end.md](retire-c-front-end.md) recorded the C
front end's diagnostics in `tests/verdicts/`, and the compiler in
`compiler/` (B below) now copies them exactly. Once C is gone, those
recordings and the corpus's expected outputs are the only reference besides
the specification. So whatever C does by accident becomes the rule unless the
specification decides otherwise. This document lists the gaps stage 1
turned up, shows what both front ends do, and proposes a rule for each, ready
to drop into the specification.

Line numbers refer to `docs/specification.typ` at `ffe64f07`.

## 1. How the evidence was gathered

- **C**: `build/bone check FILE` (Release build at `ffe64f07`).
- **B**: `compiler/` built once with `bone build compiler -o compiler.wasm`
  and run from the module, `bone run --dir=source=… --dir=prelude=src
  --dir=out=… compiler.wasm -- --ownership FILE`, which prints each phase's
  diagnostics in C's format. B was never run in the interpreter.
- **Recordings**: a scan of the eight files of `tests/verdicts/` (six
  `checks-*` trees of 1,925 units each, `format-corpus` with 1,284 units and
  `format-altered` with 2,556) and of the expected standard error of the
  corpus (`tests/programs/*/*.stderr` and the `stderr` of `case.json` runs,
  593 outputs with errors).

Unless a section says otherwise, B prints exactly what C prints for every
program below, so each listing shows one output.

## 2. How a change reaches the recordings

A rule that changes diagnostics has to reach two kinds of expected output.

- **`tests/verdicts/`** holds what C said. `compiler_checks` and
  `compiler_front_end` hold B to it, and the `recorded_verdicts` test
  (`record_verdicts.py --check`) fails when a recording is not what C says
  now. Editing a recording by hand therefore breaks `recorded_verdicts`
  unless C says the same thing.
- **The corpus outputs** are what `bone check`, `bone build` and `bone run`
  print. After stage 2 (in progress), `check`, `build`, `run --wasm` and
  `test --wasm` run on B, so most of these follow B and are updated with
  `run.py --update` like any other expected output.

That leaves three ways to land a rule before stage 6:

- **(a) Change C and B together** and run `record_verdicts.py`. This is best
  when the C change is a few lines. The recordings remain C's own word.
- **(b) Change B, and state the rule as a filter in `record_verdicts.py`**
  applied to what C prints (sorting, dropping a known pair). This is the
  scripted form of a hand edit, and it keeps `recorded_verdicts` green. It
  works only when C's output and the source carry enough to apply the
  rule.
- **(c) Wait for stage 6.** Change B only, then regenerate the recordings
  from B and review them. This is best when the C change is costly and a
  script cannot apply the rule, as when a rule adds diagnostics C never
  produced. The cost is that, for those lines, the recordings stop being an
  independent check on B.

Each section below says which way it recommends. B changes should land after
stage 2 merges, since stage 2 adds the `--check` mode that prints the
diagnostics these rules shape.

## 3. Reporting diagnostics

### 3.1 Order

**The specification** states order only in two places. Boundaries (line
2370): "`BONE-BOUNDARY-001` and `-002` follow, in source order of their
locations". Failure (line 4242): "`BONE-FAIL-001`, `-002`, `-003` and `-008`
are decided when every function's errors are known, so they follow a file's
other type errors, in source order among themselves". "Package order" is used
(lines 2370, 3472) but not defined. C sorts a package's files by path in
byte order (`src/package.c`).

**What C and B do.** The type checker reports in the order of its passes:
results and parameters of every declaration first, bodies after, an outer
type before the type it contains, and some codes at the end.

```bone
module order

function a(x: Missing) -> Int64 {
    return true + 1
}

function b() -> Absent {
    return 0
}
```

```text
order.bone:7:17: error[BONE-TYPE-009]: unresolved declared type
order.bone:3:15: error[BONE-TYPE-009]: unresolved declared type
order.bone:4:12: error[BONE-TYPE-002]: invalid operand types for binary operator
```

Other examples from the recordings: `List<_>` reports the `_` at 3:29 before
the application at 3:24 (`declaration_forms_rejected/wildcard_argument.bone`);
`BONE-TYPE-016` comes after every other type error, out of place
(`types_records_rejected/representations.bone`); a duplicated `@entry`
function reports 9:17 before 8:1 (section 4.3).

**Recordings.** Sorting each unit's errors by file, line, column, code and
message reorders 110 units of `checks-corpus`, 114 of `checks-unimported`, 1,782
of `checks-doubled` (mostly the pairs of 4.1 and 4.3), 348 of `checks-retyped`,
127 of `checks-quoted`, 122 of `checks-armless`, 12 of `format-corpus` and
121 of `format-altered`. That is about 2,700 of 15,390 units, plus 42 of
the 593 corpus outputs with errors.

**Proposed rule** (in @diagnostics):

> A command reports its diagnostics in source order: by file in package
> order (the root package's files, then each dependency's, each package's
> files in byte order of their paths), then by line and column of the
> primary location; diagnostics at one location are ordered by code, then by
> message.

The ordering half of line 4242 then goes: "so they follow a file's other type
errors" becomes redundant. The boundary paragraph keeps its rule that
manifest errors come first, because a manifest is not a source file. It
should say so: "Errors in `bone.package` files come before every
diagnostic in a source file."

**Alternatives.**
1. Phase order, then source order within each phase. This is the same as
   the rule above in practice, because only one phase reports (3.2), and it
   is harder to state.
2. Keep C's order. That cannot be stated without describing C's passes.

**Recommendation:** the rule, by way (a). Spans in C's packages are offsets
into one buffer that already lists the files in package order, so a stable
sort of the diagnostic list before rendering is about 25 lines of C. In B
it is a `sort_by` over the list `--check` prints (about 15 lines). Do it
together with 3.6, since C's limit of 256 is applied in C's own order.

### 3.2 Phases

**The specification** says boundaries "are checked when the types check,
before effects" (line 2370) and nothing more about which checks run after an
error.

**What C and B do.** `bone_compilation_run` (`src/compilation.c`) runs
these phases: loading and parsing, then names, then types, then boundaries,
then effects, then contracts, then lowering (dropped values, `BONE-TYPE-043`,
and recursion, `BONE-CONTRACT-006` and `-007`), then ownership. It stops
after the first phase that reports an error, for the whole package. B's
phases stop the same way. An effect error earlier in the file is not shown
while a later function has a type error:

```bone
module gate

function noisy() -> Int64 effects { panic } {
    panic("no")
}

function quiet() -> Int64 effects { pure } {
    return noisy()
}

function wrong() -> Bool {
    return 1
}
```

```text
gate.bone:12:5: error[BONE-TYPE-004]: return type mismatch: expected Bool, found Int64
```

With `return true` instead, it reports `8:12: BONE-EFFECT-002`. The type
checker also reports some codes named after other areas (`BONE-EFFECT-001`,
`-010`, `BONE-CONTRACT-001`, `-003`, `BONE-RESOLVE-002`, `BONE-FAIL-*`), so
the phase is not the code's area.

**Recordings.** None change. This is the behavior the recordings already
hold.

**Proposed rule:**

> A package is checked in phases: loading and syntax; names; types, and then
> boundaries; effects; contracts; dropped values and recursion; ownership.
> When a phase reports an error, the later phases do not run, so every
> diagnostic is about the program as written rather than a consequence of an
> earlier error. Each code belongs to one phase, listed with the code.

**Alternatives.** Run every phase and report everything. That gives more
errors per run but invites the cascades of 3.3, since a later phase would see
broken types. It would also change about 300 recordings in ways no script
can predict.

**Recommendation:** the rule. It costs specification text only: the phase
of each code in the code tables, where a code is listed (section 9).

### 3.3 Duplicates and follow-on errors in the checks

**The specification**, line 4242: "A mistake is reported once: a function
whose body misuses failure is not also reported at its callers." Nothing more.

**What C and B do.**

*Exact duplicates.* A call whose inferred row has two effects the caller does
not declare reports `BONE-EFFECT-002` once per effect, with the same text at
the same place:

```bone
module dup_effect

function stop() -> Int64 effects { panic } { return 1 }
function spin() -> Int64 effects { diverge } { return 2 }
function both(flag: Bool) -> Int64 {
    return if flag { stop() } else { spin() }
}
function quiet(flag: Bool) -> Int64 effects { pure } { return both(flag) }
```

```text
dup_effect.bone:8:63: error[BONE-EFFECT-002]: call performs an effect not declared by the caller
dup_effect.bone:8:63: error[BONE-EFFECT-002]: call performs an effect not declared by the caller
```

*Follow-on type errors.* An expression whose type could not be found still
gets a type, and that type causes more errors:

```bone
module dup_type

function f(a: Bool) -> Text {
    return to_text(a) + " " + "!"
}
```

```text
dup_type.bone:4:12: error[BONE-TYPE-034]: no function of this name takes a first argument of type Bool
dup_type.bone:4:12: error[BONE-TYPE-002]: invalid operand types for binary operator
dup_type.bone:4:12: error[BONE-TYPE-002]: invalid operand types for binary operator
dup_type.bone:4:5: error[BONE-TYPE-004]: return type mismatch: expected Text, found Int64
```

There is one mistake here and four errors. The last one is wrong as well:
nothing in the program has type `Int64`.

**Recordings.** Exact duplicates appear in 1 unit of `checks-corpus`,
`-unimported` and `-armless` (the `BONE-EFFECT-002` pair in
`effects_rows/rejected.bone`), in 25 of `checks-retyped` (`BONE-TYPE-002`
pairs like the one above), in 112 of `format-altered` (`BONE-PARSE-001`
pairs, see 3.4) and in 1 corpus output. `BONE-EFFECT-002` appears in 20
units across the trees and in 4 corpus outputs. How many units hold a
follow-on type error is known only once a front end stops making them.

**Proposed rules:**

> No two diagnostics have the same code, location and message.

> A call that performs effects its caller does not declare is one
> `BONE-EFFECT-002`, at the call; its message names those effects in the
> order of the callee's row: `call performs panic and diverge, which quiet
> does not declare`.

> An expression whose type cannot be determined because of an error already
> reported takes any type without further error: an operator, call, `return`
> or condition with such an operand reports nothing more.

**Alternatives.** For `BONE-EFFECT-002`, one diagnostic per undeclared
effect, each naming its effect. That is as precise, but it is still noise
for what is one mistake at the call.

**Recommendation:** the first two rules now, by way (a). Each is about 20
lines in C (`src/effectcheck.c`) and in B. The third rule needs an audit of
every check in both type checkers for operands of the error type, which is
medium work in each. Do it by way (c), in B after stage 6.

### 3.4 Syntax errors: one per declaration

**The specification** names the codes and nothing about recovery.

**What C and B do.** Both parsers abandon a declaration after some errors
and skip to the next keyword that can begin one (`skip_declaration`,
`bone_parser_recover_declaration`). Other errors are reported and parsing
goes on. Lexical errors are found before parsing and are followed by
parse errors at the same place. So one mistake often gives several errors:

```text
cascade.bone:3:21: error[BONE-PARSE-001]: expected ',' between parameters; found ->
cascade.bone:8:9: error[BONE-PARSE-001]: expected a binding name after 'let'; found =
```

That output, for two broken functions, is the good case. The bad cases:

```bone
module eof

function f() -> Int64 {
    return match 1 {
        _ => 0
```

```text
eof.bone:6:1: error[BONE-PARSE-001]: expected '}' after match arms; found end of file
eof.bone:6:1: error[BONE-PARSE-001]: expected '}' after block; found end of file
```

An unterminated raw text literal, character literal or block comment runs to
the end of the file and adds a "found end of file" (`raw.bone`:
`4:12 BONE-LEX-002 unterminated raw text literal`, then `10:1 BONE-PARSE-001
expected '}' after block; found end of file`). A byte the lexer rejects adds
"found invalid token":

```text
ctlbyte.bone:4:12: error[BONE-LEX-001]: invalid source byte 0x01
ctlbyte.bone:4:12: error[BONE-PARSE-011]: expected an expression; found invalid token
```

One ill-formed text literal reports `BONE-LEX-007` once per byte that is not
part of a well-formed sequence, so `"\xED\xA0\x80 and \xE2\x82"` gives five
errors (4:13, 4:14, 4:15, 4:21, 4:22). `syntax_expressions/rejected.bone`
gets four errors on line 7 and four on line 27.

One message is also wrong. Naming a tuple element reports the kind of the
end of the file, at a name:

```text
eof2.bone:4:16: error[BONE-PARSE-024]: tuple expression elements cannot be named; found end of file
```

B copies that deliberately: `compiler/parse_expressions.bone`,
`skip_tuple_element_name`, sets the token's kind to `eof`.

**Recordings.** Units with more than one syntax error: 87 in
`checks-corpus` (from 87 to 136 in the other checks trees), 53 in
`format-corpus` and 483 in `format-altered`. The rule below changes about
39 file units of each checks tree (plus the packages holding them), dropping
about 209 errors from `checks-corpus`. It changes 39 corpus outputs and most
of the 483 units of `format-altered`, whose cut copies end in the
`found end of file` pairs. Multiple `BONE-LEX-007` errors in one literal
appear in 2 units of each checks tree, 1 of `format-corpus`, 2 of
`format-altered` and 1 corpus output (`lexer_rejected/utf8.stderr`). The
`PARSE-024` wording appears in 12 checks units, 3 format units and 1 corpus
output.

**Proposed rules:**

> After a lexical or syntax error, nothing more is reported, and parsing
> resumes, at the next line whose first token is `public`, `private`, `@`,
> `record`, `enum`, `type`, `capability`, `trait`, `implementation`, `test`,
> or `function` not followed by `(`. So a top-level declaration has at most
> one lexical or syntax error.

> A text, character or raw text literal whose bytes are not well-formed UTF-8
> is one `BONE-LEX-007`, at the first byte that is not part of a well-formed
> sequence.

> A syntax error's message ends with what was found at its location, `found
> =`, or `found end of file` at the end; the end of the file is located just
> after its last byte, at column 1 of the next line when the file ends with
> a line feed.

**Alternatives.**
1. One syntax error per file. This is simpler and trivially scripted, but
   corpus files that hold one rejected case per function
   (`syntax_expressions/rejected.bone` and others) would report only their
   first, and would have to be split into many files.
2. Resume at a declaration keyword anywhere, as both parsers do now. This
   cannot be stated without the parser's details: `capability` also begins
   a parameter type.
3. Keep C's recovery. It cannot be stated, and it is the noise this section
   is about.

**Recommendation:** the three rules, by way (a). Both parsers already have
the skip. The new parts are a filter that keeps the first lexical or syntax
error of each region between such lines, and a skip that stops only at a
line's first token: about 40 lines in each parser. `BONE-LEX-007` is about 5
lines in each, and the `PARSE-024` wording is one line in each. If the C
side proves harder, the filter is easy to apply to C's output in
`record_verdicts.py` (way (b)), since the source shows where the regions
are.

### 3.5 Ownership

**The specification** (line 1149): "any later use of that local is an error
(`BONE-OWNERSHIP-001`)". It does not say how many are reported.

**What C and B do.** `run_ownership` (`src/ownership.c`) stops at the first
error in the package (`valid &&` in its loop over callables). B's
`compiler/ownership.bone` says "The C checker stops at its first error, and
so does this one":

```bone
module own

capability Clock {
    function read() -> Int64 effects { pure }
}

function first(clock: capability Clock) -> Int64 effects { pure } {
    let alias = clock
    return clock.read()
}

function second(clock: capability Clock) -> Int64 effects { pure } {
    let alias = clock
    return clock.read()
}
```

```text
own.bone:9:12: error[BONE-OWNERSHIP-001]: 'clock' is used after it was moved
```

Line 14 is never reported. The single error is the first in C's order of
callables, not necessarily the first in source order.

**Recordings.** 58 units of `checks-corpus` report an ownership error (48 to
57 in the other trees, except `checks-retyped` with 18 and `checks-doubled`
with none). Only the units with more than one mistake change, and which ones
those are is known only once a front end reports them.

**Proposed rule:**

> Ownership is checked in every function, test and lambda. Each error is
> reported, except that a moved local is reported once, at its first use
> after the move.

**Alternatives.**
1. One error per function: simple, but it hides independent mistakes in
   one body.
2. Keep one per package. That is simplest to implement, and once 3.1 sorts
   the output, the one error shown would sit at a place that depends on
   the checker's order.

**Recommendation:** the rule, by way (c). In B it is about 40 lines: drop the
`failed` short cut, and remember which locals were reported, including while
a loop settles. The C change is similar and buys nothing after stage 6, and
no script can add the errors C never found. Until then the rule's text can
land with a note that it takes effect at stage 6.

### 3.6 No limit on the number of diagnostics

**The specification** states no limit. C stops at 256 (`src/resource.c`,
`.diagnostics = 256`) and prints `bone: compilation stopped at a compiler
resource limit: diagnostic limit exceeded`. B has no limit: on 300 functions
that each `return true` from an `Int64` result, C reports 256 errors and
the message, and B reports 300. The decided plan (retire-c-front-end.md,
question 6) drops the limit with `cli_diagnostic_limit`.

**Recordings.** Units marked `limited`: 12 in `checks-corpus`, 10 in
`-unimported`, 13 in `-doubled`, 14 in `-retyped`, 12 in `-quoted` and 12
in `-armless`, 73 in all. They grow to their full lists. No corpus output is
limited.

**Proposed rule:**

> Every diagnostic is reported; there is no limit on their number.

**Recommendation:** by way (a), now. In C it is one line in `resource.c`,
plus deleting `tests/diagnostic_limit_cli.cmake` as the plan says. The
`limited` flag of `tests/recorded.py` then goes. This has to come with or
before 3.1, since sorting C's first 256 is not sorting all of them.

## 4. Small rules

### 4.1 Duplicate declarations and test labels

**The specification** says identities are "derived from the module path, the
declaration kind and the name" (line 2390) and names neither
`BONE-RESOLVE-001` nor `BONE-IDENTITY-003`.

**What C and B do.** A repeated name gets two errors at the same place, the
second a consequence of the first:

```bone
module dup_test

test "adds" { 1 + 1 == 2 }

test "adds" { 2 + 2 == 4 }
```

```text
dup_test.bone:5:6: error[BONE-RESOLVE-001]: duplicate test label in module
dup_test.bone:5:6: error[BONE-IDENTITY-003]: semantic declaration identity collides within the package
```

A repeated function name gives the same pair at the name. Checking
`src/prelude.bone` as a file of its own shows the same kind of cascade at a
larger scale: `BONE-RESOLVE-013` for the reserved module name, then 105
`BONE-RESOLVE-001`, `-014` and `BONE-IDENTITY-003` errors that follow from it.

**Recordings.** The pair appears in 27 units of each checks tree but
`doubled`, in 1,755 of `checks-doubled` (whose altered copies repeat a
declaration), and in 3 corpus outputs.

**Proposed rule:**

> A declaration whose name, or a test whose label, repeats an earlier one of
> its module in package order is `BONE-RESOLVE-001`, at the later one, which
> is otherwise not checked: it has no identity and is not an entry point.
> `BONE-IDENTITY-003` reports two `@stable` tokens that are equal within a
> package.

**Alternatives.** Keep both errors. That is two lines for one mistake.

**Recommendation:** the rule, by way (a). In `src/hir.c` and B's resolver
it is about 10 lines each: skip identity and entry checks for a declaration
already reported. Since the pair always sits at one location, way (b)
works too.

### 4.2 `public test`

**The specification** (line 2231): "Tests are private, take no parameters,
and have their effects inferred." It says nothing about modifiers.

**What C and B do.** `public test`, `private test` and `@stable(…)` before
`test` are all
`3:1: BONE-PARSE-021: test declarations do not accept annotations or modifiers`.

**Recordings.** None change (4 units per checks tree, 2 to 3 format units and 2
corpus outputs already hold it).

**Proposed rule** (in @tests):

> A test takes no modifier and no annotation: `public`, `private` or an
> annotation before `test` is `BONE-PARSE-021`.

**Alternatives.** Accept `private test`, since it is true. That adds a
second spelling of the same thing, and the formatter would have to pick one.

**Recommendation:** the rule. It costs specification text only.

### 4.3 Entry points

**The specification** (line 3244): "exactly one entry point, a public
function marked `@entry`, with no type parameters and a declared row". It
names neither `BONE-ENTRY-001` nor `-002`.

**What C and B do.** An `@entry` that is not valid still counts toward the
limit of one:

```bone
module two_entry

@entry
public function main() -> Int64 effects { pure } { return 0 }

@entry
function helper() -> Int64 effects { pure } { return 0 }
```

```text
two_entry.bone:6:1: error[BONE-ENTRY-001]: @entry requires a public nongeneric function with a body and an explicit closed effects clause
two_entry.bone:6:1: error[BONE-ENTRY-002]: a package may declare at most one @entry function
```

A repeated `@entry` function gets three errors, out of order:

```text
dup_entry.bone:9:17: error[BONE-RESOLVE-001]: duplicate declaration in module
dup_entry.bone:8:1: error[BONE-ENTRY-002]: a package may declare at most one @entry function
dup_entry.bone:9:17: error[BONE-IDENTITY-003]: semantic declaration identity collides within the package
```

**Recordings.** The `ENTRY-001` and `ENTRY-002` pair at one place appears in 1
unit of each checks tree, 3 of `checks-doubled` and 1 corpus output
(`session_rejections/entries.stderr`). `BONE-ENTRY-002` after a duplicate
appears in 1,410 units of `checks-doubled`; 4.1 removes it.

**Proposed rule** (in @entry):

> An `@entry` function that is not public, has type parameters, has no body
> or has no declared closed row is `BONE-ENTRY-001`, and is not counted as an
> entry point. Each valid `@entry` function after the first, in package
> order, is `BONE-ENTRY-002`.

**Recommendation:** the rule, by way (a): about 5 lines in `src/hir.c` and
in B's resolver.

### 4.4 `BONE-TYPE-024` and distinct types that hold capabilities

**The specification** never names `BONE-TYPE-024`. It also assumes, in four
places, that a distinct type may hold a capability. Line 1149: "*Only
capabilities are move-only*, together with records, enums, tuples and
distinct types that hold one in a field declared with a capability type".
Line 680 requires a record update's left side to hold no capability, "a
distinct or refined type whose representation is a record type". Line 1268
covers "the sources of a record, enum or distinct value that holds a
capability". Line 2364: a capability occurs in "a record, enum, tuple or
distinct type with a field or payload in which `C` occurs".

**What C and B do.** They reject every such type:

```bone
module t24a

record Holder {
    console: capability Console
}

type Wrapped = distinct Holder
```

```text
t24a.bone:7:25: error[BONE-TYPE-024]: type representations cannot contain capabilities
```

`BONE-TYPE-024` also reports a cycle of distinct or refined types (`type A =
distinct B`, `type B = distinct A`: `type representation cycle` at each), a
construction without exactly one positional argument, an argument that
does not match the representation, and a generic distinct or refined type
constructed without type arguments. The last is reported twice:

```text
t24b.bone:6:12: error[BONE-TYPE-024]: generic type construction requires explicit type arguments
t24b.bone:6:12: error[BONE-TYPE-016]: generic type constructors require explicit type arguments
```

**Recordings.** `BONE-TYPE-024` messages in the checks trees: 85 for an
argument that does not match, 40 for cycles, 20 for capabilities, 10 for
the argument count and 10 for missing type arguments. It appears in 2 corpus
outputs. Under the rules below only the missing-type-argument pair changes,
in 2 units of each checks tree but `doubled`, and in 1 corpus output.

**Proposed rules** (in @distinct, and the code tables):

> The representation of a distinct or refined type is data: one that is or
> holds a capability is `BONE-TYPE-024`, and so is a distinct or refined type
> whose representation is, through other distinct and refined types, itself.
> A construction takes exactly one positional argument of the
> representation's type (`BONE-TYPE-024`). A generic distinct or refined type
> is constructed with its type arguments written, `Id<Bool>(7)`; `Id(7)` is
> `BONE-TYPE-016`.

The word "distinct" is then removed from lines 1149, 1268 and 2364. Line
680 keeps its rule for records and drops the mention of capabilities for
distinct and refined types, since they can no longer hold one.

**Alternatives.**
1. Implement distinct types over capabilities in both front ends, with
   ownership, authority sources and boundaries. This is large work and a
   new language feature, which the freeze rules out.
2. Infer a generic distinct type's arguments from the expected type, as
   line 803 does for records and enums. That is more uniform, but it is a
   language change. It could come after stage 6.

**Recommendation:** the rules. The specification changes to match both
front ends. Reporting the missing type arguments once is about 3 lines in
each type checker, by way (a).

### 4.5 Names of the primitive types

**The specification** lets a module shadow the prelude: "a module that
declares its own `Option`, `List` or `length` uses that one" (line 2410).
`Int64`, `Bool` and `Text` are not in the prelude (line 540) and the
specification says nothing about declaring them.

**What C and B do.** They accept a declaration named `Int64`, but in a type
position `Int64` still means the primitive type, while a record literal
reaches the declaration:

```bone
module shadow

record Int64 {
    value: Bool
}

function make() -> Int64 {
    return Int64 { value = true }
}
```

```text
shadow.bone:8:5: error[BONE-TYPE-004]: return type mismatch: expected Int64, found nominal type
```

`enum Bool { yes, no }` behaves the same way. The corpus relies on this:
`names_imports/accepted` declares `record Int64 {}` and imports a `record
Text {}`, and the C unit test `test_scoped_builtin_type_precedence` asserts
it.

**Proposed rule** (in @files or @prelude):

> `Int64`, `Bool` and `Text` name the primitive types in every module. A
> record, enum, distinct or refined type, capability or trait declared with
> one of these names is `BONE-RESOLVE-001`.

**Alternatives.**
1. Full shadowing, as for the prelude: a module's own `Int64` replaces the
   primitive type there. This is consistent with line 2410, but `Int64`
   would then mean something other than the integer type, which no reader
   expects.
2. Keep C's behavior. A type that can be built but not named cannot be
   stated sensibly.

**Recommendation:** the rule, by way (a): about 10 lines in each resolver.
`names_imports/accepted` moves those two declarations to a rejected case, so
`names_imports` and its files change in each checks tree (about 4 units
each). The C unit test goes with stage 6.

### 4.6 Words in messages

**The specification** writes types as source does: `Int64`, `()`, `List<T>`,
`function(Int64) -> Int64 effects { pure }`. The bottom type is "never", which
"has no source spelling" (line 550), and the specification speaks of *text*
literals, not strings. It calls records and enums "nominal" types only in
passing (lines 355, 356, 674, 693, 743).

**What C and B do.** Mismatch messages name a kind of type
(`bone_type_name` in C, `kind_name` in B) instead of the type:

```text
vocab.bone:5:1: error[BONE-TYPE-004]: function body type mismatch: expected Int64, found Unit
vocab.bone:8:5: error[BONE-TYPE-004]: return type mismatch: expected nominal type, found Int64
vocab.bone:12:5: error[BONE-TYPE-004]: return type mismatch: expected generic type, found generic type
vocab.bone:16:5: error[BONE-TYPE-004]: return type mismatch: expected Int64, found type parameter
```

`Unit` and `Never` are not names in Bone. The corpus declares a `type Unit`
(`refined_fails_error_expressions`) and several `enum Never {}`, so these
messages can name a user's type by accident. Both front ends already have a
function that writes a type as source does (`bone_type_spell` in C, `spell`
in `compiler/type_rules.bone`), and other messages use it (`type
Option<Int64>`). An unterminated text literal is `unterminated string
literal`. `BONE-TYPE-023` says "builtin or nominal type".

**Recordings.** Type messages with these words: 16 units of `checks-corpus`,
17 of `-unimported`, 39 of `-retyped`, 16 of `-quoted` and 16 of
`-armless`. By word: `nominal type` 40 lines, `type parameter` 30, `function`
29, `generic type` 26, `Unit` 25. `string literal` appears in 3 to 5 units
of each tree, and type names in 12 corpus outputs.

**Proposed rule** (in @diagnostics):

> A message names a type as source writes it, `Point`, `Option<Int64>`,
> `()`, `T`, `function(Int64) -> Bool effects { pure }`, and the type of
> expressions that do not complete as `never`. Messages use the words of
> this specification.

**Recommendation:** the rule, by way (a). Replace the 5 calls of
`bone_type_name` in `src/typecheck.c` outside `bone_type_spell` with it, and B's 9 calls of
`kind_name` with `spell`, then change "string literal" to "text literal".
That is about 20 lines in each.

## 5. A NUL byte in a source file

**The specification** (line 327): "A source file is UTF-8 text". U+0000 is
well-formed UTF-8, and the lexical rules (lines 331 to 341) say nothing about
NUL or any other control character.

**What C and B do.** They differ. C refuses the whole file before lexing
(`src/package.c`, `src/compilation.c` and `src/formatter.c`), with no
location:

```text
bone: source contains an embedded NUL byte: 'nul.bone'
```

`bone check`, `bone fmt` and `bone build` all stop this way. B accepts a NUL
in a comment or a text literal, and outside them reports it as any other
invalid byte, with the follow-on error of 3.4:

```text
nul3.bone:4:12: error[BONE-LEX-001]: invalid source byte 0x00
nul3.bone:4:12: error[BONE-PARSE-011]: expected an expression; found invalid token
```

Other control bytes, such as 0x01, are accepted by both inside a text
literal.

**Recordings.** None. No recording or corpus case holds a NUL. C's unit test
`compilation_tests.c` (`"module bytes\0ignored"`) asserts the load error
through the C interface, which stage 6 deletes.

**Proposed rule** (in @lexical):

> A NUL byte anywhere in a source file, in a literal or a comment as well, is
> `BONE-LEX-001` at its position; a text that holds one is written `"\u{0}"`.

**Alternatives.**
1. Treat NUL as other control bytes are: allowed in literals and comments,
   `BONE-LEX-001` elsewhere. This is what B does, and it has no special
   case.
2. Keep C's load error. The error has no location, and the whole file is
   refused.

**Recommendation:** the rule. Git and most tools treat a file with a NUL as
binary, so its diffs are not shown. A source file that cannot be reviewed
works against the review surface the language is designed for, while the
escape costs nothing. It is about 10 lines in B's lexer. C stays as it is
until stage 6, since no recording involves NUL. Add a corpus `check` case
once stage 2 puts `check` on B.

## 6. A variant constructor used as a value

**The specification** lists what a function value is (line 1150): "a named
function, a lambda (@lambdas), a function-typed parameter or field". A
variant is constructed "as `Shape.circle(radius = 2)` or positionally as
`Shape.circle(2)`" (line 693). It does not say whether `Shape.circle`
without arguments is a value.

**What C and B do.** Both type checkers accept it, and neither can compile
it, for a generic enum (C's unit test
`generic_variant_constructor_identity` asserts only the type checker's
tables) or a plain one:

```bone
module choice3

enum Shape { circle(radius: Int64), empty }

function make() -> Shape {
    let build = Shape.circle
    return build(2)
}

@entry
public function main() -> Int64 effects { pure } {
    return match make() {
        circle(r) => r
        empty => 0
    }
}
```

C's `bone check`, `bone run` and `bone run --wasm` all print:

```text
choice3.bone:1:1: error[BONE-INTERNAL-006]: IR local lowering failed
```

B's checks pass (no diagnostics through `--ownership`), its IR gives the local
`build` no type, and `--build` stops with a runtime error inside the
compiler:

```text
bone: runtime error [BONE-RUNTIME-INDEX-OUT-OF-RANGE] compiler/wasm_emit.bone:604:11: index -1 is out of range for a list of length 84
```

`enum Choice<T> { some(value: T), none }` with `let build =
Choice<Int64>.some` fails the same way in both.

**Recordings.** None. No recorded unit or corpus case uses one, since C
rejects every such program with an internal error.

**Proposed rule** (with `BONE-TYPE-020`):

> An enum variant with a payload is not a value: it can only be called.
> `Shape.circle` without arguments is `BONE-TYPE-020`; wrap the call in a
> lambda, `(radius: Int64) -> Shape { Shape.circle(radius) }`. A variant
> without a payload, `Shape.empty`, is a value of its enum.

`BONE-TYPE-020` becomes "A generic function, or an enum variant with a
payload, used as a value".

**Alternatives.**
1. Make variants function values, `function(Int64) -> Shape effects { pure
   }`, lowered as the lambda above. This is a new feature, which the freeze
   rules out until stage 6.
2. A code of its own. `BONE-TYPE-020` already has the same remedy.

**Recommendation:** the rule now, by way (a): about 15 lines in each type
checker, a new corpus case, and the C unit test changed or dropped.
Revisit option 1 after stage 6 if programs want it.

## 7. Generic refined types

**The specification** allows generic refined types and expects them to run.
"A type argument is … a distinct or refined type" (line 805). "A value of a
generic refined type cannot be given as an argument" (line 3251). The
recursion check adds an edge "to the predicate of each refined type, not
generic" (line 2119). The status table marks distinct and refined types
"Implemented" (line 1128), which means both back ends.

**What C and B do.** The interpreter runs them, and B's back end refuses
them:

```bone
module programs.runtime_contracts_and_guards.generic_refined

// A refined type may be generic; constructing one checks its predicate.
type Identity<T> = refined T where true

function identity(value: Int64) -> Identity<Int64> { return Identity<Int64>(value) }

@entry
public function main(console: capability Console) -> Int64 effects { console.write<console> } {
    console.write("identity " + to_text(identity(3).value) + "\n")
    return 0
}
```

```text
$ bone run runtime_contracts_and_guards/generic_refined.bone
identity 3
$ bone run --wasm runtime_contracts_and_guards/generic_refined.bone
bone: the Wasm backend cannot run the program: the WebAssembly back end does not support this yet: runtime_contracts_and_guards/generic_refined.bone:6:61: a generic refined type
```

Generic distinct types build. `compiler/wasm_emit_body.bone`
(`refined_value`) refuses a refined type with generics because its
predicate's unit, `refinement_function`, is made with no type arguments,
while a generic callable's unit carries them (`Unit.arguments`, the `Env` of
`emit_unit`).

**Recordings.** The run `generic_refined` of `runtime_contracts_and_guards`
is `interpreter_only`, so it stops being tested when stage 4 removes the
interpreter. Five corpus files declare a generic refined type:
`contracts_checked/accepted.bone`, `runtime_contracts_and_guards/generic_refined.bone`,
`syntax_declarations/accepted.bone` and `rejected.bone`, and
`types_accepted/declared.bone`.

**Proposed rule:** none. The specification already allows them. The gap is
in the back end.

**Alternatives.**
1. **Implement them in B's back end.** The predicate unit and the unit that
   raises a refinement's error take the instance's type arguments, as a
   generic callable's do; `emit_unit` binds the definition's generics to
   them; `refined_value` passes the arguments of the constructed type.
   Entry arguments are already excluded (kind 12). About 40 to 60 lines of
   B, no C, no recording.
2. **Forbid them:** "A refined type has no type parameters
   (`BONE-PARSE-018`)." This removes a feature during the freeze, changes
   both front ends, turns four accepted corpus files into rejected ones,
   and leaves an exception to "type parameters range over data" that needs
   explaining.

**Recommendation:** implement them in B before stage 4, then drop
`interpreter_only` from the run. Add a run that constructs a generic refined
type with `try` and a `fails` error, so the error unit is covered too.

## 8. Codes the specification never names

A side finding: C emits 51 codes that appear nowhere in the specification,
among them `BONE-RESOLVE-001`, `BONE-ENTRY-001` to `-003`,
`BONE-IDENTITY-001` to `-003`, `BONE-PARSE-021`, `BONE-TYPE-024`,
`BONE-LEX-001`, `BONE-TYPE-003`, `-005`, `-006` and `-009`, and
`BONE-PACKAGE-001`. B copies them. Under "behavior not in the specification is
not allowed", each needs a line. The rules above add the ones they touch.
Recommended: a table in @diagnostics listing every code once, with its
meaning and phase (3.2), written while C still shows what each code covers,
before stage 6.

## 9. Order of work

1. Specification text for 3.2, 4.2, 4.4 (capabilities and cycles) and the
   end-of-file location of 3.4, which change no code.
2. After stage 2 merges, by way (a), one change each to C, B and the
   recordings: 3.6 (the limit), then 3.1 (order), 3.3 (duplicates and
   `BONE-EFFECT-002`), 3.4 (one syntax error per declaration, `BONE-LEX-007`,
   the `PARSE-024` wording), 4.1, 4.3, 4.4 (missing type arguments), 4.5,
   4.6 and 6.
3. B only, before stage 4: 7 (generic refined types) and 5 (NUL).
4. B only, after stage 6, by way (c): follow-on type errors (3.3) and
   ownership (3.5).
5. Before stage 6: the code table (8).

## 10. Summary

"Units" counts the recorded units of `tests/verdicts/` that change; "outputs"
counts corpus expected outputs.

| # | Gap | Recommendation | Cost in B | Cost in C | Recordings that change |
| --- | --- | --- | --- | --- | --- |
| 3.1 | Order | Source order: file in package order, line, column, then code and message | ~15 lines (sort) | ~25 lines (sort), way (a) | ~2,700 units (1,782 in `doubled`), 42 outputs |
| 3.2 | Phases | State C's phases; a phase with errors stops the later ones | None | None | None |
| 3.3 | Duplicates | No two diagnostics with the same code, location and message; one `BONE-EFFECT-002` per call, naming the effects | ~20 lines | ~20 lines, way (a) | ~160 units, 4 outputs |
| 3.3 | Follow-on type errors | An expression with an unknown type reports nothing more | Medium (audit of checks) | None: way (c), after stage 6 | Unknown until implemented |
| 3.4 | Syntax cascades | One lexical or syntax error per top-level declaration; resume at the next line beginning with a declaration word | ~40 lines | ~40 lines, way (a); script as fallback | ~40 file units per checks tree, ~480 `format-altered`, 39 outputs |
| 3.4 | `BONE-LEX-007` | One per literal, at the first bad byte | ~5 lines | ~5 lines | 15 units, 1 output |
| 3.4 | "found end of file" | Name what was found; place the end after the last byte | 1 line | 1 line | 15 units, 1 output |
| 3.5 | Ownership | Every error; a moved local once, at its first use | ~40 lines, after stage 6 | None: way (c) | Up to ~58 units per tree, known when done |
| 3.6 | Limit of 256 | No limit | None | 1 line, delete `cli_diagnostic_limit` | 73 units grow |
| 4.1 | `RESOLVE-001` + `IDENTITY-003` | A repeated name is `RESOLVE-001` only; the repeat is otherwise unchecked | ~10 lines | ~10 lines | ~1,890 units (1,755 in `doubled`), 3 outputs |
| 4.2 | `public test` | No modifier or annotation on a test: `BONE-PARSE-021` | None | None | None |
| 4.3 | `ENTRY-001` + `ENTRY-002` | An invalid `@entry` is not counted | ~5 lines | ~5 lines | 8 units, 1 output (plus 1,410 via 4.1) |
| 4.4 | `BONE-TYPE-024` | Distinct and refined representations are data; fix lines 680, 1149, 1268, 2364; missing type arguments once (`TYPE-016`) | ~3 lines | ~3 lines | 10 units, 1 output |
| 4.5 | Primitive type names | `Int64`, `Bool`, `Text` cannot be declared as types | ~10 lines | ~10 lines | ~24 units; `names_imports` case reworked |
| 4.6 | Jargon | Types written as source writes them; `never`; "text literal" | ~20 lines | ~20 lines | ~100 units, 12 outputs |
| 5 | NUL byte | `BONE-LEX-001` wherever it occurs | ~10 lines | None (load error until stage 6) | None; 1 new case |
| 6 | Variant as a value | Not a value: `BONE-TYPE-020`, wrap in a lambda | ~15 lines | ~15 lines | None; 1 new case |
| 7 | Generic refined types | Implement in B's back end | ~40-60 lines | None | None; `interpreter_only` dropped |
| 8 | Unnamed codes | A table of every code, meaning and phase | None | None | None |

## 11. Found in stage 6

Every proposal below was accepted by the owner on 2026-12-21 and has landed.

**A file that is not UTF-8.** Landed on 2026-12-21. The specification gave
codes for a literal (`BONE-LEX-007`) and for a byte that begins no token,
"outside a literal or comment" (`BONE-LEX-001`), and did not say what
ill-formed UTF-8 in a comment is, so loading stopped the compiler on an
`unreachable`. It is now `BONE-LEX-001` at the first ill-formed byte of the
comment, and the only error reported in it (@lexical). Every byte of a source
file is in a token, so no other ill-formed file reached that `unreachable`:
bytes outside literals and comments were reported already. A `bone.package`
MUST be well-formed UTF-8 as well: a line that is not is a malformed line and
stops the load, as a line with a NUL byte does (@packages). A path the host
gives may still hold other bytes; JSON writes them `\u00XX`, as the host does.

**The other arguments of a call with an erroneous one.** Landed on 2026-12-21.
The rule of 3.3 said that "an operator, call, `return` or condition with such
an operand reports nothing more". Read literally, `f(e, "x")` would say nothing
of a wrong second argument. The compiler always reported it, and the text now
says so: an argument without a type fits its parameter, and the rest of the
call is checked. Only a call whose callee has no type reports nothing of its
own. Operators follow the text as it was: with such an `e`, `e && 5` reports
nothing more.

**Written types with an error.** Landed on 2026-12-21. The rule spoke of
expressions, so other errors still followed an error in a written type. A
written type with an error in it now takes any type as well. The proposal named
`BONE-ENTRY-003` for an entry point's parameter or result, `BONE-TYPE-021` and
`-023` for a method's signature against its trait's or interface's, and a
`match` without arms on a type whose declaration is wrong. Writing a wrong type
in place of each type of the corpus found more of the same kind, which are gone
too:

- a second `BONE-TYPE-009` at a type for an argument that is wrong;
- `BONE-TYPE-023` for a wrong target of an implementation (not one concrete
  type, a duplicate), and `BONE-TYPE-021`, `-022` and `-015` where a method of
  that implementation is called or its trait is a bound;
- `BONE-FAIL-002` to `-007` for a function whose row has a wrong `fails<E>`;
- `BONE-TYPE-011` for `with` on a `distinct` or `refined` type whose
  representation is wrong, and `BONE-TYPE-027`, `-032` and `BONE-ENTRY-003` for
  one whose representation holds a capability (`BONE-TYPE-024`).

An error that no right type would avoid is still reported
(`tests/programs/independent_errors_rejected`). A `match` with arms that misses
a value is one, although the value may be of a wrong type: a part that is wrong
counts as having values there. Every part of a function type is now looked at,
where the first wrong one hid the others.

**What an added or removed declaration holds, in a merge conflict.** Landed on
2026-12-21. `bone diff` lists what a declaration that is only in one version
holds; a conflict of `bone merge` said only `ours added it` or `ours removed
it`. The line `holds:` now stands under both, with what the declaration holds in
that side, or held in base. It is there too when theirs' version of a
declaration both sides added is compared with ours'.

The compiler's hidden modes `--ir` and `--ir-all`, which printed the IR and
which the specification never mentioned, are gone as well.
