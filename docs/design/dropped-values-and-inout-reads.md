# Design: dropped values, and reading an `inout` place in another argument

Status: draft for the owner's approval, 2026-12-15. No compiler code lands
before the rules in section 3 are approved. The one new code proposed here,
`BONE-TYPE-043`, was free at commit ce7fdd8f on every local branch; check
again when the work lands, since other designs are in flight.


> **Owner's decisions, 2026-12-15.** All five recommendations in §4 are accepted.

## 1. Summary

- **Statement position.** An expression whose value is not used is in
  *statement position*: a statement of a block, and also the last expression
  of a block whose value nothing uses (a loop body, the block of an `if`
  without `else`, the body of a function or lambda that returns `()`), and the
  branches of an `if`, `match` or `recover` that is itself in statement
  position. There the expression's value is dropped. `if c { advance(inout p) }`
  and `while … { advance(inout p) }` become legal, and so does a `()`
  function that ends in such a call.
- **Which values may be dropped.** A value of type `()`, or the result of a
  call that can change something: it passes an `inout` argument or receiver,
  or its effect row is not empty. Anything else dropped is `BONE-TYPE-043`:
  `x == 1`, `count`, `p.at + 1`, `width(span)` with `width` pure. The rule
  reads the signature the program already has; there is no `@must_use` or
  `@discardable` annotation. `let _ = e` stays the explicit way to drop any
  value.
- **Reads in other arguments.** A call evaluates its arguments, then takes
  its `inout` and `borrow` places. Any argument may *read* a place the call
  takes, wherever it is written: `report(inout p, found(code, current(p),
  message))` is legal and passes the token `p` holds before the call. An
  argument still may not *change* or *move* such a place:
  `put(inout p, bump(inout p))` and `put(bump(inout p), inout p)` are
  `BONE-OWNERSHIP-002`, an assignment or a capability move inside an argument
  is `BONE-OWNERSHIP-003`. The rule no longer depends on where in the list
  the `inout` argument is written.
- No new syntax, no change to evaluation order, no parser change, and no
  change to either back end's call sequence.

## 2. Motivation

Both frictions come from `compiler/`, the self-hosted parser.

**Dropped values.** The parser's primitives return what they consumed:
`advance(p: inout Parser) -> Token`, `accept(…) -> Bool`, `need(…) -> Token`,
`expect(…) -> Bool`. Most callers want only the change to `p`. In the middle
of a block a dropped result is fine today. As the last expression of a loop
body or of an `if` without `else` it is a type error (`BONE-TYPE-002`,
`BONE-TYPE-008`), and as the last expression of a `()` function it is
`BONE-TYPE-004`. So `parser.bone` has

```bone
/// Consumes the current token, unless it is the end.
function step(p: inout Parser) -> () effects { pure } {
    let _ = advance(inout p)
}
```

used 68 times, and ten more `let _ = …` lines (`let _ = accept(inout p,
Kind.right_brace)` in `parse_declarations.bone:436`, `let _ = need(inout p,
Kind.comma, …)` in `parse_patterns.bone:120`, `let _ = generic_parameters(inout
p, false, false)` …). The wrapper exists only because `advance(inout p)` cannot
end the body of the recovery loop in `parse_declarations.bone:432`.

The current rule is also inconsistent in the other direction: in the middle
of a block anything may be dropped, so `v == 2` on its own line, a typo for
`v = 2`, and `sq(v)` with `sq` pure both check today without a word.

**Reads in an `inout` call.** `report_current` exists to make one call
legal:

```bone
function report_current(p: inout Parser, code: Text, message: Text) -> () effects { pure } {
    let token = current(p)
    report(inout p, found(code, token, message))
}
```

`report(inout p, found(code, current(p), message))` is
`BONE-OWNERSHIP-003: owned use or move occurs while local is borrowed`.
`parse_expressions.bone:46` writes the same two-step form by hand, and so do
many of the 74 `let token = current(p)` lines. The rule is positional: with
the parameters swapped, `put(current(p), inout p)` is accepted today, and
`put(inout p, current(p))` is not, though both pass the same value.

The check comes from the first, lexical borrow checker (`cbec429e`, "add
lexical borrow checking"): an `inout` argument begins a loan at its position
in the list, and every later use of the local conflicts with it. Rust's rule
without two-phase borrows; nothing in the specification asks for it. The
specification mentions `BONE-OWNERSHIP-003` only for lambdas
(@lambdas: "the snapshot would be taken while the local is lent").

**Other languages.**

| Language | Dropped values | Read beside an `inout` |
| --- | --- | --- |
| Swift | Unused call result is a warning unless `@discardableResult`; `x == 1` warns "result of operator unused". | Accepted: the access of an `inout` argument begins after the other arguments are evaluated, so `f(&x, x.count)` is fine. |
| Rust | `;` drops anything; `#[must_use]` on types (`Result`) and functions warns; an unused comparison warns. A tail expression in a `()` block must be `()`: Bone's friction today, solved there by `;`. | `v.push(v.len())` accepted (two-phase borrows); `f(&mut x, g(&mut x))` rejected. |
| Go | Only calls and receives may be statements; `x == 1` and `len(s)` as statements are errors ("is not used"). Any call result may be dropped. | No `inout`. |
| Zig | Every non-`void` value must be used or written `_ = f();`. Error. | No `inout`. |

Bone has no semicolons, so Rust's escape is not available, and Bone has no
warnings in practice (`BONE_SEVERITY_WARNING` exists but no check emits it),
so the rule must be an error that has no false alarms. Go's split, calls
versus everything else, is close. Bone can do better than Go without
annotations: the effect row and the `inout` markers already say whether a
call can do anything besides compute its value. A pure call with no `inout`
argument whose value is dropped is dead code, like `len(s)` in Go.

## 3. Proposed specification text

For `docs/specification.typ`. Dates are left for the owner's decision.

### 3.1 In "Expressions and statements" (after the table)

```typst
*Statement position.* An expression is in _statement position_ when nothing uses its value:

- a statement of a block that is not the block's last expression, and the last expression of a block whose value is not used: the body of a `while`, `loop` or `for`, the block of an `if` without `else`, the body of a function or lambda whose result type is `()`, and a block in statement position;
- the branches of an `if` with `else`, the arms of a `match`, and the arms of a `recover`, when the `if`, `match` or `try` is itself in statement position.

A block, `if`, `match` or `try … recover` in statement position has type `()`, and its branches need not have one type.

*Dropped values.* The value of an expression in statement position is dropped. A value of type `()` is dropped silently. Any other value may be dropped only when the expression is a call --- of a function, an operation, a method or a function value, with or without `try` --- that can change something besides producing its value: it passes an `inout` argument or receiver, or its effect row is not empty, counting `panic`, `diverge`, `fails<E>` and an effect-row parameter. So `advance(inout p)`, `inout seen.insert(key)` and `try parse(text)` may stand alone. Any other expression in statement position whose type is not `()` is `BONE-TYPE-043`: a comparison (`x == 1`, where `x = 1` was meant), a name, a literal, a field, an operator, a record update, a lambda, or a call of a pure function without `inout` arguments, which computes a value and throws it away. To drop such a value deliberately, bind it to `_`: `let _ = width(span)`. Decided by the owner on 2026-12-__.
```

In the table row for `if`: `[Expression; without else, or where its value is
not used, it is a statement (see below).]`. In @for, replace "(a body that ends
in a value is `BONE-TYPE-002`)" with "(its last expression is in statement
position, below)". The grammar does not change.

### 3.2 In "Parameter modes" (replaces the paragraph that begins "Two arguments of one call")

```typst
*The places a call takes.* A call evaluates its arguments from left to right; then it takes the places of its `inout` and `borrow` arguments and of an `inout` receiver, and runs. While the arguments are evaluated, any of them may read a place the call takes, wherever the `inout` argument is written: in `report(inout p, found(code, current(p), message))`, `found` receives the token `p` holds before the call. The read is a value (@value-semantics); nothing the callee does to `p` reaches it. A lambda written as an argument may capture the local, and receives the same value. An argument MUST NOT change or move a place the call takes: passing an overlapping place `inout` to a call inside an argument, as in `put(inout p, bump(inout p))` or `put(bump(inout p), inout p)`, is `BONE-OWNERSHIP-002`; assigning to an overlapping place inside an argument, or moving a capability out of it, is `BONE-OWNERSHIP-003`.

Two arguments of one call MUST NOT name overlapping places if either is `inout` (`BONE-OWNERSHIP-002`): `swap(inout pair.0, inout pair.1)` is allowed, `swap(inout pair.0, inout pair.0)` is not, and neither is `f(inout p, inout p.at)` or `f(inout p, borrow p)`. A capability or bound capability operation cannot be moved out of a `borrow` or `inout` parameter (`BONE-OWNERSHIP-004`), nor in a `match` or `recover` guard (`BONE-OWNERSHIP-005`). An `inout` parameter is visible in the callee's `ensures` clause with its final value, and `old(…)` gives its value on entry. Decided by the owner on 2026-12-__.
```

In @lambdas delete the sentence "A lambda written as an argument of a call
cannot capture a local that an `inout` argument of the same call holds
(`BONE-OWNERSHIP-003`), since the snapshot would be taken while the local is
lent." and the matching row of the lambda diagnostics table.

### 3.3 Diagnostics and changes

A new table after the one for binding tests:

```typst
Dropped values and the places a call takes have these codes:

#spec-table(
  (1.25fr, 2.6fr),
  ([Code], [Meaning]),
  (
    ([`BONE-TYPE-043`], [A value dropped in statement position that is not `()` and not the result of a call that passes an `inout` argument or has a non-empty effect row. For a comparison the message adds: `did you mean '='?`]),
    ([`BONE-OWNERSHIP-002`], [Also: an argument passes `inout` a place that overlaps an `inout` or `borrow` argument of the same call, wherever it is written.]),
    ([`BONE-OWNERSHIP-003`], [An argument assigns to, or moves a capability out of, a place its call takes as `inout` or `borrow`. No longer: reading such a place, or capturing it in a lambda.]),
    ([`BONE-TYPE-002`, `BONE-TYPE-004`, `BONE-TYPE-008`], [No longer: a loop body, the block of an `if` without `else`, or a `()` function body that ends in a value.]),
  ),
)
```

Under "Changed": "A value may be dropped where nothing uses it, including at
the end of a loop body, an `if` without `else` and a `()` function; a dropped
value that no call produced is rejected (@expressions)." and "An argument may
read a place that its call takes `inout`, wherever it is written
(@parameter-modes)."

## 4. Decisions for the owner

1. **Where may a value be dropped?**
   *Recommendation:* everywhere its value is unused, as in 3.1, including the
   end of a `()` function and the arms of a statement-position `match`.
   *Alternatives:* (a) only loop bodies and the block of an `if` without
   `else`, keeping `()` function bodies strict; (b) nowhere implicitly, as
   Zig: keep `let _ =` and also reject dropping in the middle of a block.

2. **Which dropped values are errors?**
   *Recommendation:* every value except `()` and the result of a call that
   passes `inout` or has a non-empty row (`BONE-TYPE-043`). No annotations.
   *Alternatives:* (a) as Go: any call may be dropped, only non-calls are
   rejected, so `width(span)` alone is accepted; (b) as today in the middle of
   a block: anything may be dropped; (c) as Rust and Swift: a `must_use`
   annotation on functions or types.

3. **Is a dropped capability special?**
   *Recommendation:* no. A capability comes out of a call that either has an
   effect (then dropping it is like dropping any result) or is pure (then
   `BONE-TYPE-043` already applies). A capability a by-value parameter moved
   into the call is gone either way, and a later use says so
   (`BONE-OWNERSHIP-001`). *Alternative:* reject implicitly dropping a value
   that is or holds a capability, requiring `let _ =`.

4. **May other arguments read a place the call takes `inout`?**
   *Recommendation:* yes, in any argument, before or after the `inout` one,
   including a lambda's capture; the value is the one before the call.
   *Alternatives:* (a) allow plain reads but keep the lambda-capture rule;
   (b) keep today's positional rule (reads before the `inout` argument only).

5. **May another argument change the place, if it is written before the
   `inout` argument?** Today `put(bump(inout p), inout p)` is accepted (bump
   runs, then `put` takes the new `p`) and `put(inout p, bump(inout p))` is
   not. *Recommendation:* reject both (`BONE-OWNERSHIP-002`): "other
   arguments may read the place, not change it" is one rule with no position
   in it. No `.bone` file in the repository writes either form.
   *Alternatives:* (a) keep today's behavior for changes (before: accepted,
   after: rejected); (b) as Swift: read every `inout` place when the call
   starts, after the arguments, and accept changes in any argument, which
   changes both back ends' call sequence.

## 5. Implementation sketch

**Commit 1: dropped values** (about 250 lines of C, plus tests and spec).

- `src/typecheck.c`: check a block in statement position with its last
  expression as a statement and type `()`: loop bodies, the block of an
  `if` without `else`, `()` function and lambda bodies. An expression
  statement whose expression is an `if`, `match` or `try … recover` is
  checked with its branches in statement position and type `()`, so the
  "arms must produce the same type" checks are skipped there.
- `src/ir.c`: a statement-position branch whose type is not `()` is lowered
  as a block `{ e }` holding one expression statement, so the IR stays
  "every branch has the construct's type" and neither back end changes:
  both already drop the value of an expression statement.
- The `BONE-TYPE-043` check needs the call's effect row, which for a private
  callee is inferred after type checking. It walks the IR once, after
  inference, at each `BONE_IR_STATEMENT_EXPRESSION` and each lowered branch:
  accept type `()`; accept a call whose `effects` slice is non-empty, that
  has an `effect_parameter`, or that passes an `BONE_ACCESS_EXCLUSIVE`
  operand or receiver; report anything else. About 60 lines, in the pass that
  already reads `expression->as.call.effects` (or a small function next to
  `src/ownership.c`'s walk).
- Run on `examples/`, `tests/programs/`, `compiler/` and the experiments
  packages; fix what `BONE-TYPE-043` reports (expected: few, all real dead
  code) in the same commit.

**Commit 2: reads beside `inout`** (about 40 lines changed in
`src/ownership.c`, net shorter).

- `analyze_call`: begin the loans of every `inout` and `borrow` operand and
  receiver first (`begin_loan` keeps its checks), then analyze the by-value
  operands, so a change before the `inout` argument conflicts as one after it
  does.
- In the place case of `analyze_expression`, a copy (not a move) no longer
  conflicts with a loan; a move, an assignment (`analyze_assignment`) and a
  nested loan still do, with today's codes.
- Delete the lambda-capture loop under `BONE_IR_EXPR_LAMBDA` (about 20
  lines).
- Back ends: no change. Nothing can change the place while the arguments are
  evaluated, so when the `inout` value is read does not matter. Two places
  matter for the recent hand-over of a whole local to a call that cannot
  fail, and both are already right: `hand_over_inout_locals`
  (`src/interpreter.c`) runs after every operand is evaluated, and every
  read copies, adding a reference; in Wasm, `lower_arguments`
  (`src/wasm_emit_body.c`) clears the local after the operands, and
  `lower_borrowed` *holds* (retains) a direct read of the local when the
  call assigns it (`bone_ir_expression_assigns` counts the call's own
  `inout` argument), so a by-value read of `p` beside `inout p` is a
  reference of its own and the callee's in-place write copies first. A read
  inside a nested call (`current(p)`) ends before the hand-over. The cost: a
  read that keeps part of `p` alive across the call (passing `p.log`
  itself) makes the callee copy that part instead of writing in place.
  The corpus test below pins the semantics so a later optimization cannot
  break it.

**Commit 3: `compiler/`** (mechanical). The self-hosted parser does not
change: both rules are checker rules. The Bone code gets simpler: delete
`step` and write `advance(inout p)` (68 calls), drop the ten `let _ =`, and
inline `report_current`/`report_previous` where the call reads better, and
the hand-written `let token = current(p)` before `report(inout p, …)`.
`bone check` and `bone test` of `compiler/` on both back ends.

## 6. Tests

- `tests/programs/dropped_values/`: a `while` and a `for` ending in
  `advance(inout p)`; an `if` without `else` ending in a call that returns a
  `Bool`; a `()` function ending in an `inout` call; a statement-position
  `match` whose arms return `Int64` and `()`; a dropped `try` call and a
  dropped capability-operation result. Prints the final state; interpreter
  and Wasm agree.
- `tests/programs/inout_sibling_reads/`: `put(inout p, current(p))`;
  `put(inout p, p)` where `put` appends to `p.log` in place and then prints
  the second argument, which must show the old log (catches aliasing after
  the hand-over on both back ends); a lambda argument that captures `p`; an
  `inout` receiver with an argument that reads it; the same calls in a
  function that can fail (no hand-over).
- C unit tests (`tests/compilation_tests.c`): `BONE-TYPE-043` for `x == 1`
  in the middle of a block (message names `=`), a pure call, a field, and a
  pure branch of a statement-position `if`; accepted: `let _ = width(span)`,
  an operation returning a value. `BONE-OWNERSHIP-002` for
  `put(inout p, bump(inout p))`, `put(bump(inout p), inout p)`,
  `f(inout p, inout p.at)`, `f(inout p, borrow p)`;
  `BONE-OWNERSHIP-003` for an assignment to `p` inside an argument and for
  moving a capability out of a lent record. `exclusive_copy` in
  `tests/ir_tests.c` and the lambda case in `compilation_tests.c` flip to
  accepted.

## 7. What it does not do

- No warnings and no `must_use` or `discardable` annotation. The dropped
  result of an effectful call is accepted even when it is probably needed,
  such as the text `files.read(path)` returns.
- `let _ = e` is unchanged and drops anything, pure or not.
- No change to evaluation order: arguments left to right, then the call. No
  change to which places may be `inout` (no list elements, no `.value`).
- `p = f(inout p)` and `p op= e` keep their rules; only call arguments
  change.
- No parser or grammar change, in C or in `compiler/`.
