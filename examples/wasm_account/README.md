# Wasm account credit

This example compiles a pure account-credit function once, then calls the same
Wasm instance several times from Node. The postcondition requires the result
to be at least the balance at entry. The host owns the account balances and
commits a result only when the call succeeds; a rejected call leaves its host
balance unchanged. A second host account demonstrates overflow and recovery.

From the repository root, with a Wasm-enabled `sol` executable on `PATH` and
Node with Wasm BigInt support:

```sh
sol build examples/wasm_account -o account.wasm
node examples/wasm_account/run.mjs account.wasm
```

For the pinned Node 12, add both experimental flags:

```sh
node --experimental-modules --experimental-wasm-bigint examples/wasm_account/run.mjs account.wasm
```

Node 12 also prints an experimental modules warning.

The module follows the ABI in [docs/wasm-backend.md](../../docs/wasm-backend.md).
It has no imports. The entry point is exported under its Sol name, `launch`,
and takes and returns `Int64` values as BigInts. A failed call traps; the
runner catches the `WebAssembly.RuntimeError` and reads the exported
`sol_failure_code` global (the numeric `SolInterpreterCode`), the
`sol_failure_span_start` / `sol_failure_span_end` globals (byte offsets into
the package source, used to show the failing expression) and
`sol_failure_message` (a pointer to the message text in the exported
`memory`). The heap and the failure globals are reset at the start of every
call, so the instance stays usable after a failure.

Output:

```text
debit rejected: code=19 at `result >= old(balance)`: ensures contract was not satisfied; balance=500
zero credit: balance=500
credit: balance=625
overflow rejected: code=7 at `balance + credit`: checked Int64 arithmetic overflow; balance=9223372036854775807
recovery: balance=9223372036854775807
```

Assertions enforce these outcomes and make Node exit unsuccessfully on a
mismatch. The export names and failure codes are not yet a stable ABI
(ROADMAP.md, step 9). This example is not a production account or capability
adapter.
