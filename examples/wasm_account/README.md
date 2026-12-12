# Wasm account credit

This example compiles a pure account-credit function once, then calls the same
Wasm instance multiple times from Node. The postcondition requires the result
to be at least the balance at entry. The host owns the account balances and
commits a result only when the call succeeds; a rejected call leaves its host
balance unchanged. A second host account demonstrates overflow and recovery.

From the repository root, with a Wasm-enabled `sol` executable on `PATH` and
Node with Wasm BigInt support:

```sh
sol emit-wasm examples/wasm_account -o account.wasm
node examples/wasm_account/run.mjs account.wasm
```

For the pinned Node 12, use both experimental flags in the second command:

```sh
node --experimental-modules --experimental-wasm-bigint examples/wasm_account/run.mjs account.wasm
```

Node 12 may print an experimental modules warning. The module has no imports.
The runner checks for its unique
function export and reads the `sol.p42.failure_code.unstable` and
`sol.p42.failure_site.unstable` globals after each call, without writing them.
These globals and their codes and site identifiers are **provisional
diagnostics**, not a stable ABI. Site identifiers may vary between builds.

Expected output (the positive site values are shown as placeholders):

```text
debit rejected: code=14 site=<debit-site> balance=500
zero credit: balance=500 code=0 site=0
credit: balance=625 code=0 site=0
overflow rejected: code=2 site=<overflow-site> balance=9223372036854775807
recovery: balance=9223372036854775807 code=0 site=0
```

The overflow site must differ from the debit site. Assertions enforce these
outcomes and cause Node to exit unsuccessfully on a mismatch. This example is
not a production account or capability adapter; it demonstrates only this
specific supported source and the current provisional diagnostics.
