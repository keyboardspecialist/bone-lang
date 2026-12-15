# Failure

**Status: implemented**, in the interpreter and the WebAssembly back end
(`docs/wasm-backend.md` describes the lowering). This replaced the built-in
`Result` and `Option` types. Paragraphs marked *Settled* record rules the
implementation fixed where the agreed design was silent.

## Summary

A function that can fail says so in its effect row and returns its real result
type. Failure is an effect, like `panic` and `diverge`, not a value wrapped
around the result. Callers mark each call that can fail, and either let the
failure propagate or recover from it. Contracts state when a function fails:
a `fails` line with `when` is a guard that makes the function fail on entry,
so the body does not repeat it.

```bone
enum AccountError {
    overdrawn(short: Int64),
    frozen,
}

function withdraw(account: inout Account, amount: Int64) -> Int64
effects { fails<AccountError> }
requires { amount > 0 }
ensures { account.balance == old(account.balance) - amount }
fails {
    AccountError.frozen when account.frozen
    AccountError.overdrawn(amount - account.balance) when account.balance < amount
}
{
    account.balance -= amount
    return account.balance
}
```

## Declaring: `fails<E>`

- `fails<E>` is an effect atom. Like `panic` and `diverge` it needs no
  capability: failing requires no authority.
- `E` is any copyable data type; in practice an enum. A function may list
  several: `effects { fails<ParseError>, fails<IoError> }`. There is no wrapper
  type to unify them.
- Effect rows are inferred for private functions and declared on public ones,
  as today, so `fails<E>` appears in every public signature that can fail.
- Function types carry it (`function(Text) -> Int64 effects { fails<ParseError> }`),
  capability operations and trait methods may declare it, and a generic
  function's effect-row parameter carries it through callbacks.
- `pure` means no effects, so a function that can fail is not `pure`. Contract
  predicates, guards and refinement predicates must still be pure and so
  cannot fail.

*Settled.*

- An error type is concrete data that can be copied: `Int64`, `Bool`, `Text`,
  `()`, tuples, and records, enums, distinct and refined types built from
  those, including instances of generic types such as `Option<Int64>`. It
  cannot hold a function or a capability and cannot mention a type parameter
  (`BONE-FAIL-009`), so every error a program can raise has a type known when it
  is compiled.
- Two `fails` atoms are the same effect exactly when their error types are the
  same type.
- A function may declare `fails<E>` and never fail; its callers still write
  `try`. The declared row is the contract.
- The errors of a private function without an `effects` clause are inferred
  from its body and its guards: the types it `fail`s with, the types of the
  errors of its `fails` guard lines, and those its `try` calls let propagate.
  Pattern lines of a `fails` clause add nothing. Function bodies are checked callee first so this is known at each
  call. Functions that call each other in a cycle are inferred together; a
  `recover` block on a call into such a cycle cannot be checked until the cycle
  is settled and is rejected with `BONE-FAIL-010`, which asks for an `effects`
  clause on the callee.
- A capability operation may declare `fails<E>` like a function, with or
  without a body. An interface's operation that declares it lets each
  implementation written in Bone fail with that error; an implementation may
  declare fewer errors, not more (`BONE-EFFECT-011`). The host can raise an
  error of a bodyless operation's row: the call then ends as if the
  operation's body had executed `fail e` at the call, its `ensures` is not
  checked and the pattern lines of its `fails` block are; an error of no
  declared type is `BONE-RUNTIME-TYPE-INVARIANT` (specification, "Failure
  raised by the host"). In the C embedding API a host operation returns a
  `BONE_HOST_VALUE_FAILED` value; in a built module, an import whose
  operation can fail returns an outcome object (`docs/wasm-backend.md`).

## Raising: `fail`

`fail <expression>` ends the current function with that error. Its type must be
one of the function's declared error types (`BONE-FAIL-004`). It is a statement,
like `panic`, and may appear wherever `return` may, including a
`require … else { … }` block. A guard line of a `fails` clause raises an error
the same way, on entry (see Contracts).

*Settled.* Like `panic`, `fail` is not allowed in a contract or refinement
predicate (`BONE-PARSE-022`). In a test body `fail` may raise any
error type: a test has no effect row to declare it in.

## Calling: `try`

Every call to something whose effect row contains `fails<…>` is written with
`try`:

```bone
let balance = try withdraw(inout account, 50)
```

- Without a `recover` block the failure propagates: the calling function ends
  with the same error and must itself declare `fails<E>` for it
  (`BONE-FAIL-003`).
- `try` covers exactly one call (`BONE-FAIL-001` when the marker is missing). A
  call that cannot fail must not be marked (`BONE-FAIL-002`).
- The marker exists so the places a function can exit early are visible when
  reading its body.

*Settled.*

- `try` is written directly before the call and binds to it alone:
  `try f(x) == 5` compares the result of `try f(x)`. The call may be in
  parentheses; besides a call, only a record update may follow `try` (see
  below), and anything else is a parse error (`BONE-PARSE-027`). The operands
  of the call are evaluated first and are not covered: a failing call among
  them needs its own `try`, and its failure is never taken by the outer
  `recover` block.
- `try` covers the outermost operation of its operand only. In
  `try load(id) with { balance = 0 }` it covers the update; if `load` can
  fail it needs its own `try`: `try (try load(id)) with { balance = 0 }`.
  The `BONE-FAIL-001` for the unmarked inner call says so.
- *Validating update* (owner's decision, 2026-12-14). `try p with { … }`,
  where the update's type is a refined type that names an error with
  `fails`, can fail exactly as `try Type(x)` construction can: when the
  predicate is false on the new record it fails with that error, declared,
  inferred or recovered as for any call. Without `try` a false predicate stays
  a defect (`BONE-RUNTIME-REFINEMENT-VIOLATION`). `try` on an update of a plain
  record, a distinct type or a refined type that names no error is
  `BONE-FAIL-002`. Nested updates each need their own `try`. A contract cannot
  use `try`, so an update in a contract that builds an invalid refined value
  stops with `BONE-RUNTIME-REFINEMENT-VIOLATION` rather than making the clause
  false.

  ```bone
  type Account = refined Ledger where self.balance >= 0 fails BankError.overdrawn

  function withdraw(account: Account, amount: Int64) -> Account
  effects { fails<BankError> } {
      return try account with { balance = account.value.balance - amount }
  }
  ```
- A call in a context that must be pure (a contract or refinement predicate,
  a match or recover guard, a loop invariant or measure, the proof of
  `unreachable`) cannot fail at all (`BONE-FAIL-008`).
- A call through a callback whose type has an open effect row
  (`function(Int64) -> Int64 effects R`) names no error type. Whatever `R`
  stands for is already in the calling function's own row, so such a call is
  written without `try` and a failure passes through it. This is the one place
  a function can end early without a marker. The call that supplies the
  failing callback (`try apply(value, risky)`) is marked as usual.

## Recovering: `recover`

```bone
let balance = try withdraw(inout account, 50) recover {
    frozen => 0
    overdrawn(short) => {
        log.write("short")
        return 0 - short
    }
}
```

- The arms are patterns over the call's error types, as in `match`, and must be
  exhaustive for every error type they mention (`BONE-FAIL-005`). An error type
  no arm mentions propagates.
- Without a success arm (below), each arm either produces a value of the
  call's result type, which becomes the value of the whole expression, or
  leaves the function (`return`, `fail`, `panic`, `break`, `continue`); any
  other type is `BONE-FAIL-006`.
- To keep an outcome as data, recover into an ordinary enum of your own, with a
  success arm for the result; no compiler-known result type is involved.

### Binding a whole error

An arm may bind the entire error value by naming its type:

```bone
return try reserve(sku, count) recover {
    out_of_stock(_) => 0
    other: InventoryError => { fail other }
}
```

- `name: Type => …` matches every error of that type not matched by an
  earlier arm and binds it. Re-raising the rest of an enum is one line, and
  scalar errors are readable (`message: Text => …`, `code: Int64 => …`).
- The bare type name without a binding (`InventoryError => …`) is a type
  test: it matches every error of the type and binds nothing.
- Exhaustiveness per error type is unchanged; a typed binding completes it.

*Settled.*

- The type is written in full and compared exactly with the call's error
  types, so tuples, `()` and instances of generic types can be named
  (`pair: (Int64, Text)`, `nothing: ()`, `missing: Option<Int64>`), and two
  instances of one generic type can be told apart. A bare type name is a type
  test by name, without type arguments. `()` alone names the unit type without
  binding it.
- `_: Type` is a binding named `_`, as in `let _ = …`.
- A typed binding may have an `if` guard like any arm; a guarded arm does not
  count toward exhaustiveness. An unguarded typed binding completes its type,
  and a later arm for that type is unreachable (`BONE-MATCH-001`).
- The bound value must be bindable like any pattern binding: data, not a
  capability or a function (`BONE-TYPE-028`). The binding may have the name of
  a variant of the enum: `low: Level => …` binds the error, it is not the
  variant.
- A type that is neither one of the call's error types nor its result type is
  `BONE-FAIL-007`.

### A success arm

A `recover` block may also have an arm for the call's result, written the same
way with the call's result type. When it is present, the arms no longer have
to produce the call's result type: every arm, success and error, produces one
common type, which is the type of the whole expression.

```bone
let worked = try parse(text) recover {
    value: Int64 => true
    ParseError => false
}
```

- `name: ResultType => …` binds the result; `ResultType => …` ignores it. For
  a call that returns `()` the arm is `() => …` or `nothing: () => …`.
- Without a success arm the rules are as above: a successful call's value is
  the value of the expression and every arm produces that type or leaves.
- Error types that no arm mentions still propagate.
- If the call's result type is also one of its error types, an arm naming that
  type is ambiguous and is rejected (`BONE-FAIL-011`); give the error a type of
  its own.

*Settled.*

- A success arm is an arm that names the call's result type: `name: Type`
  (the exact type), the bare type name (by name: `Int64`, `Receipt`, a type
  parameter `T`), or `()` for a unit result. Destructuring patterns and `_`
  are always about errors.
- It may appear anywhere among the arms. There is at most one: a second is
  unreachable (`BONE-MATCH-001`). It cannot have an `if` guard (`BONE-FAIL-012`),
  since it takes every result.
- The common type is decided as in `match`: the type the context expects,
  else the type of the first arm that has one. A mismatch is `BONE-FAIL-006`.
  Arms that leave the function do not constrain it; if every arm leaves, the
  expression has no value, as a `match` whose arms all leave. The call itself
  is checked as without the arm.
- The ambiguity rule also rejects what would otherwise be an error type test:
  `Int64 => …` on a call that returns `Int64` and declares `fails<Int64>` is
  `BONE-FAIL-011`, with or without a binding. A bare name that names the result
  type and also fits an error type another way (a variant of an error enum
  with that name, or another instance of the same generic type) is
  `BONE-FAIL-007`; `name: Type` says which type is meant, and `variant()`
  names the variant.
- A result that cannot be bound (a capability or a function value) can only
  be taken by the bare type name, which is possible for named types only.

### Arm patterns

*Settled.* A call can fail with several unrelated types, so each error arm's
pattern is about exactly one of them, chosen by its shape:

| Pattern | Is about |
|---|---|
| `frozen`, `overdrawn(short)` | the error enum that has that variant |
| `Rejected { code = c }` | the error record of that name |
| `true`, `(left, right)` | the `Bool` or tuple error type |
| `-1`, `"timeout"` | the `Int64` or `Text` error type |
| `AccountError`, `Int64`, `Text`, `()` | that error type as a whole, by name: it matches every error of the type and binds nothing |
| `other: AccountError`, `message: Text`, `missing: Option<Int64>` | that error type, written in full: it matches every error of the type and binds it |
| `_` | the call's only error type; rejected when there are several |

An arm that names the call's result type instead is the success arm:

| Pattern | Is about |
|---|---|
| `value: Int64`, `Int64` | the result of a call that returns `Int64`, bound or ignored |
| `nothing: ()`, `()` | the result of a call that returns `()` |

A pattern that fits none of the call's error types, or more than one, is
`BONE-FAIL-007`: a variant name two of the error enums share, a name that is a
variant of one error type and the name of another, or a bare type name with
two instances of one generic type (`fails<Option<Int64>>,
fails<Option<Text>>`), which `name: Type` tells apart. A name that is both a
variant of an enum and that enum's own name is the variant. A bare name never
binds the whole value; `name: Type` does. Arms may have guards, tried in order
as in `match`; a guarded arm does not count toward exhaustiveness, and an arm
no error can reach is `BONE-MATCH-001`. The block needs at least one arm
(`BONE-PARSE-027`). Exhaustiveness is per error type: to recover from one
variant of an enum and pass the others on, a typed binding re-raises the rest
(`other: InventoryError => { fail other }`).

Arms, and the lines of a `fails` clause, are separated by a new line or a
comma; two on one line without a comma are `BONE-PARSE-001`. As in `match`, a line that begins with `(` continues the expression
before it, so a tuple pattern after an arm value needs the comma. A line that
begins `() =>` or `-` starts a new arm. In a `fails` clause a new line that has a
`when` starts the next guard even when it begins with `(` or `-`; a pattern
line that begins with `(` after another line still needs the comma.

## Arguments on failure

When a call fails, its `inout` arguments are left as they were before the call.
A failed call has no effect on the caller's values. Effects already performed
through capabilities (output written, a host operation completed) are not
undone.

## Contracts

- `requires` is unchanged.
- `ensures` describes normal return only. `result` and the final values of
  `inout` parameters are available. The `success =>` and `failure =>`
  qualifiers are removed.
- `fails { … }` describes failure. It has two kinds of line:

  ```bone
  fails {
      AccountError.frozen when account.frozen
      AccountError.overdrawn(amount - account.balance) when account.balance < amount
      IoError
  }
  ```

  - A *guard*, `<error> when <condition>`, says when the function fails and
    with what. The error is an expression, written as after `fail`: a value of
    one of the function's declared error types. On entry, after `requires`,
    the guards are tried in written order. The first whose condition is true
    makes the function fail with that line's error before the body runs.
    Later conditions are not evaluated, so a condition may rely on every
    earlier one being false (`PriceError.no_units when units == 0` followed
    by `PriceError.expensive(total / units) when total / units > 100`).
  - An *error pattern* is a line without `when` (`IoError`, `overdrawn(_)`).
    It says the body may fail with an error that matches it. It is for
    failures whose cause is not a fact about the arguments, such as a host
    operation failing or an error passed on from a call.
  - Conditions and error expressions are pure, are evaluated in the state
    `requires` sees, and cannot use `old(…)` or `result`.
  - When a `fails` block is present, every error the body raises, by `fail` or
    by a propagating `try`, must match one of its pattern lines. A guard's own
    error needs no pattern line, so a block with only guards forbids the body
    to fail.
- The rule about the body's errors is checked at run time like `requires` and
  `ensures`, in both back ends: a violated `fails` clause is a contract
  failure, not a `fail`.
- The contract view shows the `fails` block, so a reader learns which errors a
  function produces and exactly when, without opening the body.

The first version checked a conditioned line against what the body did, so
the body had to repeat each condition and every condition was evaluated on
every call. A guard is the check itself, so its two violations ("returned
although the condition held", "failed although it did not hold") cannot
occur and no longer exist.

*Settled.*

- The clauses are written in the order `effects`, `requires`, `ensures`,
  `fails`, each at most once. Functions, capability operations with a body,
  implementation methods and a trait's method declarations may have a `fails`
  clause; a trait method's clause binds every implementation (specification,
  Contracts on abstractions).
- A line is an error pattern when it is exactly pattern-shaped (`true`,
  `false`, a parenthesized list, or a name optionally followed by one
  parenthesized or braced list) and is not followed by `when`. Every other
  line is a guard. So `IoError`, `timeout`, `overdrawn(_)`,
  `Rejected { code = c }`, `(left, right)` and `_` are patterns;
  `AccountError.frozen when account.frozen`, `"negative" when code < 0`,
  `-1 when x < 0`, `(high, low) when low > high` and `code when code > 100`
  are guards. A guard without `when` is `BONE-PARSE-001`. A block needs at
  least one line (`BONE-PARSE-017`).
- A pattern line follows the table above, over the error types the function
  declares. A `fails` clause on a function that cannot fail, or a pattern line
  about a type it does not declare, is `BONE-FAIL-007`.
- A guard's error is typed like the operand of `fail`: with exactly one
  declared error type that type is the expected type, so the type arguments of
  a generic error may be left out. Its type must be one of the function's
  declared error types (`BONE-FAIL-004`, also on a function with no `fails<…>`
  at all) and a valid error type (`BONE-FAIL-009`). A type name alone is not a
  value (`BONE-TYPE-033`): `AccountError when c` is rejected. A private
  function without an `effects` clause gains the type of a guard's error as it
  gains the type of a `fail` in its body.
- The first version's form, `frozen when account.frozen`, is a guard whose
  error is the unqualified name `frozen`, and is rejected as an unresolved
  name (`BONE-RESOLVE-002`): an enum variant is written `AccountError.frozen`.
- `old(…)` and `result` are rejected in both parts of a guard
  (`BONE-PARSE-017`). A call that can fail is rejected (`BONE-FAIL-008`).
  Otherwise both parts obey the rules of contract predicates
  (`BONE-CONTRACT-002`), including that no contract expression may call a
  function or operation that takes an `inout` argument.
- Guards and pattern lines are independent. A guard's error type need not
  appear in a pattern line, and a guard's failure is never checked against the
  pattern lines.
- Order of evaluation: `requires`; then the guards in written order (a guard's
  condition and, if it holds, its error; nothing after the first guard that
  holds); then the `old(…)` snapshots, which only `ensures` reads; then the
  body; then `ensures`. When a guard holds there is no snapshot, no body and
  no `ensures` check, and nothing is written back to `inout` arguments.
- Guards read the entry state. A runtime error while evaluating one (a
  division by zero, overflow, a refinement violated while building the error
  value) is that runtime error, on entry, located in the expression.
- When the body fails, `ensures` is skipped, nothing is written back, and the
  error is checked against the pattern lines.
- A violation is reported with code `BONE-RUNTIME-FAILS-VIOLATION` and the
  message `fails contract was not satisfied: the function failed with an error
  that no line of its fails clause allows`, located where the error was
  raised: the `fail` statement, or, for an error that came in through a `try`,
  the `fail` statement or guard line in the callee that raised it.
- A violated clause is a runtime error like any other contract violation: it
  is not an error value and cannot be recovered.

## Unhandled failure

- An entry point may declare `fails<E>`. A failure that reaches the host ends
  the run with a runtime error naming the error value and the place that
  raised it: the `fail` statement or the guard line.
- A test whose expression fails is a failed test.

*Settled.* The runtime error has code `BONE-RUNTIME-UNHANDLED-FAILURE`, the
location of the `fail` statement that raised the error or of the guard line
(the start of its error expression), and the message
`unhandled failure: ` followed by the error value, rendered the same way by
both back ends:

| Value | Rendering |
|---|---|
| `Int64` | decimal: `42`, `-7` |
| `Bool`, `()` | `true`, `false`, `()` |
| `Text` | in double quotes, with `"`, `\`, line feed, carriage return and tab written `\"`, `\\`, `\n`, `\r`, `\t`, and every other code point below 32, and 127, written `\u{h}` (`"\u{1B}[0m"`) |
| tuple | `(1, "a")` |
| record | `Rejected { code = 3, reason = "late" }`, or `Empty {}` |
| enum value | `AccountError.frozen`, `AccountError.overdrawn(10)` |
| distinct or refined value | `Cents(250)` |

Type arguments are not shown (`Option.some(3)`). The message is printed
whole, however long, as a `panic` message is. In `bone test` the failed test
is reported with the same location and message.
- `panic`, contract violations, overflow and the other runtime errors are not
  failures in this sense: they cannot be recovered and are not declared with
  `fails`.

## `Option`

Absence is not an error. `Option<T>` becomes an ordinary generic enum provided
by the standard prelude, `enum Option<T> { none, some(value: T) }`, and is
matched like any other enum. The `?` operator is removed. Generic enums and
records become copyable when their type arguments are, so an `Option<Int64>`
copies like an `Int64`.

*Settled.*

- The prelude is a Bone source file (`src/prelude.bone`, module `bone.prelude`)
  compiled with every package. Its public declarations are visible in every
  module without `use`, after the module's own declarations and its imports,
  so a module that declares its own `Option` uses that one. The module name
  `bone.prelude` is reserved (`BONE-RESOLVE-013`).
- A value of a generic enum or record may be written without type arguments
  (`Option.some(3)`, `Option.none`, `Box { value = 1 }`). Each type parameter
  is taken from the expected type when that is an instance of the same generic
  type; a parameter still unknown is fixed by the first field or payload
  argument, in source order, whose declared type mentions it; a parameter
  still unknown after that is an error (`BONE-TYPE-016`). The expected type
  comes from a `return` or final body expression, a declared parameter, field
  or payload type, the target of an assignment, an annotated
  `let name: Type = value` (the annotation was added for this), the other
  operand of `==` or `!=`, the other branch of an `if`, or an earlier arm of a
  `match` or `recover`.
- A generic record or enum value is copyable when everything it holds is,
  under its type arguments. A value whose type still mentions a type parameter
  is not.
- A host sees `Option<Text>` results (`Configuration.read`) as before.

## What is removed

- The `Result` type and the `ok` and `err` built-ins.
- The compiler-known `Option` type and the `some` and `none` built-ins, in
  favor of the prelude enum.
- The `?` operator.
- The `success =>` and `failure =>` contract qualifiers.

`fail`, `try`, `recover`, `fails` and `when` become reserved words. `fail` is
used as an identifier in existing test programs, which are renamed as part of
the change.

The diagnostics that only these constructs could raise are retired with them:
`BONE-TYPE-026` (propagation) and `BONE-CONTRACT-005` (outcome qualifiers).
`?` is no longer a token.

## Diagnostics

| Code | Meaning |
|---|---|
| `BONE-FAIL-001` | a call that can fail is not marked with `try` |
| `BONE-FAIL-002` | `try` on a call or record update that cannot fail |
| `BONE-FAIL-003` | an error propagates out of a function that does not declare it |
| `BONE-FAIL-004` | `fail`, or the error of a `fails` guard line, with a type the function does not declare |
| `BONE-FAIL-005` | `recover` arms are not exhaustive for an error type they mention |
| `BONE-FAIL-006` | a `recover` arm neither yields the call's result type nor leaves; with a success arm, the arms do not produce one common type |
| `BONE-FAIL-007` | an error pattern fits none, or more than one, of the error types; a `name: Type` arm whose type is neither the result type nor an error type of the call; a bare name that names the result type and also fits an error type; a `fails` clause on something that cannot fail |
| `BONE-FAIL-008` | a call that can fail where the code must be pure, including the error or the condition of a `fails` guard line |
| `BONE-FAIL-009` | a type that cannot be an error type |
| `BONE-FAIL-010` | `recover` on a call whose errors are still being inferred |
| `BONE-FAIL-011` | a `recover` arm names a type that is both the result type and an error type of the call |
| `BONE-FAIL-012` | a guard (`if`) on the success arm |
| `BONE-TYPE-033` | a type name used as a value, such as the error of a guard |
| `BONE-CONTRACT-002` | among other impurities, a contract expression that calls something taking an `inout` argument |
| `BONE-PARSE-027` | `try` not directly before a call or record update; `recover` without arms |
| `BONE-RESOLVE-013` | a module named `bone.prelude` |
| `BONE-RUNTIME-FAILS-VIOLATION` | the body failed with an error no line of the `fails` clause allows |
| `BONE-RUNTIME-UNHANDLED-FAILURE` | a failure reached the host |

A mistake is reported once: a function whose body misuses failure (an
unmarked call, a rejected `recover` block) is not also reported at its
callers. `BONE-FAIL-001`, `-002`, `-003` and `-008` are decided when every
function's errors are known, so they follow the other type errors of a file,
in source order among themselves.

## Tools

- `bone contracts` shows `fails<E>` atoms and the `fails` block, its lines
  verbatim, with the rest of a signature; `--stats` counts public functions
  with a `fails` clause.
- `bone diff` reports added and removed error types and `fails` lines, compared
  as text, as a facet of their own, `failure:`. A change that only removes them
  is `fails less (compatible for callers)`, one that only adds them is
  `fails more (may break callers)`, and any other is `changed (unknown)`.
  Guards are ordered, so two more changes are `changed (unknown)`: the guards
  both versions have are in a different order (shown as
  `fails order: guards reordered`), or a guard was removed from before a guard
  that stays, whose cases it took.
- `bone inspect` shows the error of a guard as `"error"` on its obligation and
  the written type of a typed pattern as `"type"`.
- `bone fmt`, `bone show`, `bone patch` and `bone merge` handle the new syntax
  like any other.

## Not in this version

- A block form that recovers from several calls at once.
- Converting a refinement violation at construction into a `fails` error.
- Deriving the effect row from the `fails` block, or the reverse.
