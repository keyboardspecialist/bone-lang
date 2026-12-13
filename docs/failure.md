# Failure

**Status: design agreed, not implemented.** This replaces the built-in `Result` and
`Option` types. It is built after the old Wasm pipeline is removed
(ROADMAP.md, step 5).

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
  capability operations may declare it, and a generic function's effect-row
  parameter carries it through callbacks.
- `pure` means no effects, so a function that can fail is not `pure`. Contract
  predicates, guards and refinement predicates must still be pure and so
  cannot fail.

## Raising: `fail`

`fail <expression>` ends the current function with that error. Its type must be
one of the function's declared error types. It is a statement, like `panic`,
and may appear wherever `return` may, including a `require … else { … }` block.

## Calling: `try`

Every call to something whose effect row contains `fails<…>` is written with
`try`:

```sol
let balance = try withdraw(account, 50)
```

- Without a `recover` block the failure propagates: the calling function ends
  with the same error and must itself declare `fails<E>` for it.
- `try` covers exactly one call. A call that cannot fail must not be marked.
- The marker exists so the places a function can exit early are visible when
  reading its body.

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
  exhaustive for every error type they mention. An error type no arm mentions
  propagates.
- Each arm either produces a value of the call's result type, which becomes the
  value of the whole expression, or leaves the function (`return`, `fail`,
  `panic`, `break`, `continue`).
- To keep an outcome as data, recover into an ordinary enum of your own; no
  compiler-known result type is involved.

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

## Unhandled failure

- An entry point may declare `fails<E>`. A failure that reaches the host ends
  the run with a runtime error naming the error value and the `fail` site.
- A test whose expression fails is a failed test.
- `panic`, contract violations, overflow and the other runtime errors are not
  failures in this sense: they cannot be recovered and are not declared with
  `fails`.

## `Option`

Absence is not an error. `Option<T>` becomes an ordinary generic enum provided
by the standard prelude, `enum Option<T> { none, some(value: T) }`, and is
matched like any other enum. The `?` operator is removed. Generic enums and
records become copyable when their type arguments are, so an `Option<Int64>`
copies like an `Int64`.

## What is removed

- The `Result` type and the `ok` and `err` built-ins.
- The compiler-known `Option` type and the `some` and `none` built-ins, in
  favor of the prelude enum.
- The `?` operator.
- The `success =>` and `failure =>` contract qualifiers.

`fail`, `try`, `recover`, `fails` and `when` become reserved words. `fail` is
used as an identifier in existing test programs, which are renamed as part of
the change.

## Not in the first version

- A block form that recovers from several calls at once.
- Converting a refinement violation at construction into a `fails` error.
- Deriving the effect row from the `fails` block, or the reverse.
