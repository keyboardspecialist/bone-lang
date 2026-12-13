# Failure

**Status: implemented**, in the interpreter and the WebAssembly back end
(`docs/wasm-backend.md` describes the lowering). This replaced the built-in
`Result` and `Option` types. Paragraphs marked *Settled* record rules the
implementation fixed where the agreed design was silent.

## Summary

A function that can fail says so in its effect row and returns its real result
type. Failure is an effect, like `panic` and `diverge`, not a value wrapped
around the result. Callers mark each call that can fail, and either let the
failure propagate or recover from it. Contracts state when a function fails.

```sol
enum AccountError {
    overdrawn(short: Int64),
    frozen,
}

function withdraw(account: inout Account, amount: Int64) -> Int64
effects { fails<AccountError> }
requires { amount > 0 }
ensures { account.balance == old(account.balance) - amount }
fails {
    frozen when account.frozen
    overdrawn(short) when account.balance < amount
}
{
    if account.frozen { fail AccountError.frozen }
    if account.balance < amount {
        fail AccountError.overdrawn(amount - account.balance)
    }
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
  (`SOL-FAIL-009`), so every error a program can raise has a type known when it
  is compiled.
- Two `fails` atoms are the same effect exactly when their error types are the
  same type.
- A function may declare `fails<E>` and never fail; its callers still write
  `try`. The declared row is the contract.
- The errors of a private function without an `effects` clause are inferred
  from its body: the types it `fail`s with and those its `try` calls let
  propagate. Function bodies are checked callee first so this is known at each
  call. Functions that call each other in a cycle are inferred together; a
  `recover` block on a call into such a cycle cannot be checked until the cycle
  is settled and is rejected with `SOL-FAIL-010`, which asks for an `effects`
  clause on the callee.
- A capability operation with a body may declare `fails<E>` like a function.
  An operation the host provides, or one that is the source of a `handle`,
  is still recognized by having exactly its one own effect, so in this
  version it cannot also declare `fails<E>`: `sol run` does not accept it as
  a host operation (`SOL-RUN-003`) and `handle` does not accept it as a
  source (`SOL-HANDLER-001`). A handler's provider operation must be pure,
  as before. Neither a handler nor the host can therefore raise an error.
- A scalar (`--i64`) entry may have `panic` and `fails<E>` effects and no
  others.

## Raising: `fail`

`fail <expression>` ends the current function with that error. Its type must be
one of the function's declared error types (`SOL-FAIL-004`). It is a statement,
like `panic`, and may appear wherever `return` may, including a
`require … else { … }` block.

*Settled.* Like `panic`, `fail` is not allowed in a contract or refinement
predicate (`SOL-PARSE-022`). A `fail` inside a `region` or a `handle` body runs
the same cleanup a `return` there runs. In a test body `fail` may raise any
error type: a test has no effect row to declare it in.

## Calling: `try`

Every call to something whose effect row contains `fails<…>` is written with
`try`:

```sol
let balance = try withdraw(account, 50)
```

- Without a `recover` block the failure propagates: the calling function ends
  with the same error and must itself declare `fails<E>` for it
  (`SOL-FAIL-003`).
- `try` covers exactly one call (`SOL-FAIL-001` when the marker is missing). A
  call that cannot fail must not be marked (`SOL-FAIL-002`).
- The marker exists so the places a function can exit early are visible when
  reading its body.

*Settled.*

- `try` is written directly before the call and binds to it alone:
  `try f(x) == 5` compares the result of `try f(x)`. The call may be in
  parentheses; anything else after `try` is a parse error (`SOL-PARSE-027`). The operands of the call are evaluated
  first and are not covered: a failing call among them needs its own `try`,
  and its failure is never taken by the outer `recover` block.
- A call in a context that must be pure (a contract or refinement predicate,
  a match or recover guard, a loop invariant or measure, the proof of
  `unreachable`) cannot fail at all (`SOL-FAIL-008`).
- A call through a callback whose type has an open effect row
  (`function(Int64) -> Int64 effects R`) names no error type. Whatever `R`
  stands for is already in the calling function's own row, so such a call is
  written without `try` and a failure passes through it. This is the one place
  a function can end early without a marker. The call that supplies the
  failing callback (`try apply(value, risky)`) is marked as usual.

## Recovering: `recover`

```sol
let balance = try withdraw(account, 50) recover {
    frozen => 0
    overdrawn(short) => {
        log.write("short")
        return 0 - short
    }
}
```

- The arms are patterns over the call's error types, as in `match`, and must be
  exhaustive for every error type they mention (`SOL-FAIL-005`). An error type
  no arm mentions propagates.
- Each arm either produces a value of the call's result type, which becomes the
  value of the whole expression, or leaves the function (`return`, `fail`,
  `panic`, `break`, `continue`); any other type is `SOL-FAIL-006`.
- To keep an outcome as data, recover into an ordinary enum of your own; no
  compiler-known result type is involved.

*Settled: error patterns.* A call can fail with several unrelated types, so
each arm's pattern is about exactly one of them, chosen by its shape:

| Pattern | Is about |
|---|---|
| `frozen`, `overdrawn(short)` | the error enum that has that variant |
| `Rejected { code = c }` | the error record of that name |
| `true`, `(left, right)` | the `Bool` or tuple error type |
| `AccountError`, `Int64`, `Text` | that error type as a whole: it matches every error of the type |
| `_` | the call's only error type; rejected when there are several |

A pattern that fits none of the call's error types, or more than one, is
`SOL-FAIL-007`: a variant name two of the error enums share, or a name that
is a variant of one error type and the name of another. A name that is both
a variant of an enum and that enum's own name is the variant. A type test
names the type without arguments, so two instances of one generic type
(`fails<Option<Int64>>, fails<Option<Text>>`) cannot be told apart in a
`recover` block and can only propagate together; give such errors distinct
types. As in `match`, a bare name never binds the whole
value, so an `Int64` or `Text` error can be recognized but its value cannot be
read in the arm; give errors whose value matters an enum or record type. Arms
may have guards, tried in order as in `match`; a guarded arm does not count
toward exhaustiveness, and an arm no error can reach is `SOL-MATCH-001`. The
block needs at least one arm (`SOL-PARSE-027`). Exhaustiveness is per error
type: to recover from one variant of an enum and pass the others on, the
other arms re-raise (`unknown(sku) => { fail InventoryError.unknown(sku) }`).

Arms, and the lines of a `fails` clause, are separated by a new line or a
comma. As in `match`, a line that begins with `(` continues the expression
before it, so a tuple pattern after an arm value or a `when` condition needs
the comma.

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
- `fails { … }` describes failure. Each line is an error pattern, optionally
  followed by `when <condition>`:

  ```sol
  fails {
      frozen when account.frozen
      overdrawn(short) when account.balance < amount
      IoError
  }
  ```

  - Conditions are evaluated on entry, in the state `requires` sees, so they
    are written without `old(…)`.
  - **If the function fails with an error that matches a line with a
    condition, that condition held on entry.**
  - **If any line's condition held on entry, the function does not return
    normally.**
  - A line without `when` says only that the function may fail with that
    error; it is for failures whose cause is not a fact about the arguments,
    such as a host operation failing.
  - Every error a function fails with must match some line when a `fails`
    block is present.
- All of these are checked at run time like `requires` and `ensures`, in both
  back ends: a violated `fails` clause is a contract failure, not a `fail`.
- The contract view shows the `fails` block, so a reader learns which errors a
  function produces and exactly when, without opening the body.

*Settled.*

- The clauses are written in the order `effects`, `requires`, `ensures`,
  `fails`, each at most once. Functions and capability operations may have a
  `fails` clause. Trait and implementation methods cannot declare contracts
  at all, as before, so they declare `fails<E>` but no `fails` clause.
- A line's pattern follows the table above, over the error types the function
  declares. A clause on a function that cannot fail, or a line about a type it
  does not declare, is `SOL-FAIL-007`. Names a pattern binds are not in scope
  in the `when` condition, which is about the entry state only: `result` and
  `old(…)` are rejected there (`SOL-PARSE-017`), and the condition must be
  pure (`SOL-FAIL-008` for a call that can fail).
- Lines are independent. An error may match several lines; every conditioned
  line it matches must have held. A block needs at least one line
  (`SOL-PARSE-017`).
- Order of evaluation: `requires`, then every `when` condition, then the
  `old(…)` snapshots, then the body. Every condition is evaluated on every
  call, whichever way the call ends, so a condition must be safe to evaluate
  for all arguments `requires` admits (a division by zero in one is a runtime
  error on entry).
- On normal return the `ensures` clauses are checked first, then the rule
  that no condition held. On failure only the `fails` lines are checked, in
  order: `ensures` is skipped and nothing is written back.
- A violation is reported with code `SOL-RUNTIME-FAILS-VIOLATION` and one of:
  - `fails contract was not satisfied: the function returned although this
    condition held on entry`, at the condition;
  - `fails contract was not satisfied: the function failed with this error
    although its condition did not hold on entry`, at the condition;
  - `fails contract was not satisfied: the function failed with an error that
    no line of its fails clause allows`, at the `fail` statement.
- A violated clause is a runtime error like any other contract violation: it
  is not an error value and cannot be recovered.

## Unhandled failure

- An entry point may declare `fails<E>`. A failure that reaches the host ends
  the run with a runtime error naming the error value and the `fail` site.
- A test whose expression fails is a failed test.

*Settled.* The runtime error has code `SOL-RUNTIME-UNHANDLED-FAILURE`, the
location of the `fail` statement that raised the error, and the message
`unhandled failure: ` followed by the error value, rendered the same way by
both back ends:

| Value | Rendering |
|---|---|
| `Int64` | decimal: `42`, `-7` |
| `Bool`, `()` | `true`, `false`, `()` |
| `Text` | in double quotes, with `"`, `\`, newline, carriage return and tab written `\"`, `\\`, `\n`, `\r`, `\t` |
| tuple | `(1, "a")` |
| record | `Rejected { code = 3, reason = "late" }`, or `Empty {}` |
| enum value | `AccountError.frozen`, `AccountError.overdrawn(10)` |
| distinct or refined value | `Cents(250)` |

Type arguments are not shown (`Option.some(3)`). The whole message is cut off
at 191 bytes. In `sol test` the failed test is reported with the same
location and message. The cut is made at a byte, as for a `panic` message,
so it can split a multi-byte character or an escape.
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

- The prelude is a Sol source file (`src/prelude.sol`, module `sol.prelude`)
  compiled with every package. Its public declarations are visible in every
  module without `use`, after the module's own declarations and its imports,
  so a module that declares its own `Option` uses that one. The module name
  `sol.prelude` is reserved (`SOL-RESOLVE-013`).
- A value of a generic enum or record may be written without type arguments
  (`Option.some(3)`, `Option.none`, `Box { value = 1 }`). Each type parameter
  is taken from the expected type when that is an instance of the same generic
  type; a parameter still unknown is fixed by the first field or payload
  argument, in source order, whose declared type mentions it; a parameter
  still unknown after that is an error (`SOL-TYPE-016`). The expected type
  comes from a `return` or final body expression, a declared parameter, field
  or payload type, the target of an assignment, an annotated
  `let name: Type = value` (the annotation was added for this), the other
  operand of `==` or `!=`, the other branch of an `if`, or an earlier arm of a
  `match` or `recover`.
- A generic record or enum value is copyable when everything it holds is,
  under its type arguments. A value whose type still mentions a type parameter
  is not.
- A host sees `Option<Text>` results (`Arguments.get`, `Configuration.read`)
  as before.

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
`SOL-TYPE-026` (propagation) and `SOL-CONTRACT-005` (outcome qualifiers).
`?` is no longer a token.

## Diagnostics

| Code | Meaning |
|---|---|
| `SOL-FAIL-001` | a call that can fail is not marked with `try` |
| `SOL-FAIL-002` | `try` on a call that cannot fail |
| `SOL-FAIL-003` | an error propagates out of a function that does not declare it |
| `SOL-FAIL-004` | `fail` with a type the function does not declare |
| `SOL-FAIL-005` | `recover` arms are not exhaustive for an error type they mention |
| `SOL-FAIL-006` | a `recover` arm neither yields the call's result type nor leaves |
| `SOL-FAIL-007` | an error pattern fits none, or more than one, of the error types; a `fails` clause on something that cannot fail |
| `SOL-FAIL-008` | a call that can fail where the code must be pure |
| `SOL-FAIL-009` | a type that cannot be an error type |
| `SOL-FAIL-010` | `recover` on a call whose errors are still being inferred |
| `SOL-PARSE-027` | `try` not directly before a call; `recover` without arms |
| `SOL-RESOLVE-013` | a module named `sol.prelude` |
| `SOL-RUNTIME-FAILS-VIOLATION` | a `fails` clause was violated |
| `SOL-RUNTIME-UNHANDLED-FAILURE` | a failure reached the host |

A mistake is reported once: a function whose body misuses failure (an
unmarked call, a rejected `recover` block) is not also reported at its
callers. `SOL-FAIL-001`, `-002`, `-003` and `-008` are decided when every
function's errors are known, so they follow the other type errors of a file,
in source order among themselves.

## Tools

- `sol contracts` shows `fails<E>` atoms and the `fails` block with the rest
  of a signature; `--stats` counts public functions with a `fails` clause.
- `sol effects` prints the error type of each `fails` atom, including inferred
  ones (`"error"` in the JSON form).
- `sol diff` reports added and removed error types and `fails` lines as a
  facet of their own, `failure:`. A change that only removes them is
  `fails less (compatible for callers)`, one that only adds them is
  `fails more (may break callers)`, and any other is `changed (unknown)`.
- `sol fmt`, `sol show`, `sol patch` and `sol merge` handle the new syntax
  like any other.

## Next revision

**Status: agreed in outline, syntax awaiting sign-off, not implemented.** Three
changes decided after writing real programs with the first version. Nothing
above this section changes until they are built.

### Conditioned `fails` lines are guards

Today a `fails` line with `when` is checked against what the body does, so the
body has to repeat the guard and every condition has to be safe to evaluate on
every call. Instead, a conditioned line *is* the guard:

```sol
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

- A conditioned line is `<error expression> when <condition>`. The error
  expression is what would follow `fail`: a pure expression of one of the
  function's declared error types. It replaces the pattern the first version
  wrote there.
- On entry, after `requires`, the lines are tried in written order. The first
  one whose condition is true makes the function fail with that line's error,
  before the body runs. Later conditions are not evaluated, so a line may rely
  on every earlier condition being false
  (`no_units when units == 0` followed by `expensive when total / units > 100`).
- A line without `when` stays a pattern, as today: the body may fail with an
  error that matches it. When a `fails` block is present, every error the body
  raises must match one of these lines; an error the block does not allow is
  still a contract violation.
- Conditions and error expressions are pure, are evaluated in the state
  `requires` sees, and cannot use `old(…)` or `result`.
- The two violation kinds about conditions ("returned although the condition
  held", "failed although the condition did not hold") disappear, because both
  are now true by construction. The contract view shows exactly when a
  function fails and with what.

### Binding a whole error

A `recover` arm may bind the entire error value by naming its type:

```sol
return try reserve(sku, count) recover {
    out_of_stock(_) => 0
    other: InventoryError => { fail other }
}
```

- `name: Type => …` matches every error of that type not matched by an
  earlier arm and binds it. It makes re-raising the rest of an enum one line,
  and makes scalar errors readable (`message: Text => …`).
- The bare type name without a binding remains a type test, as today.
- Exhaustiveness per error type is unchanged; a typed binding completes it.

### A success arm

A `recover` block may also have an arm for the call's result, written the same
way with the call's result type. When it is present, the arms no longer have
to produce the call's result type: every arm, success and error, produces one
common type, which is the type of the whole expression.

```sol
let worked = try parse(text) recover {
    value: Int64 => true
    ParseError => false
}
```

- `name: ResultType => …` binds the result; `ResultType => …` ignores it.
- Without a success arm the rules are as today: a successful call's value is
  the value of the expression and every arm produces that type.
- Error types that no arm mentions still propagate.
- If the call's result type is also one of its error types, an arm naming that
  type is ambiguous and is rejected; give the error its own type.

## Not in the first version

- A block form that recovers from several calls at once.
- Converting a refinement violation at construction into a `fails` error.
- Deriving the effect row from the `fails` block, or the reverse.
