# Wasm account credit

This example compiles a pure account-credit function once, then calls the same
Wasm instance several times from Node. The postcondition requires the result
to be at least the balance at entry. The host owns the account balances and
commits a result only when the call succeeds; a rejected call leaves its host
balance unchanged. A second host account demonstrates overflow and recovery.

From the repository root, with a Wasm-enabled `bone` executable on `PATH` and
Node with Wasm BigInt support:

```sh
bone build examples/wasm_account -o account.wasm
node examples/wasm_account/run.mjs account.wasm
```

For Node 12, add the experimental flags:

```sh
node --experimental-modules --experimental-wasm-bigint examples/wasm_account/run.mjs account.wasm
```

The runner uses the JavaScript host [host/bone.mjs](../../host/bone.mjs),
which implements the stable module interface in
[docs/wasm-backend.md](../../docs/wasm-backend.md) ("Module interface" and
"JavaScript host"). `program.run([balance, credit])` passes the two `Int64`
data parameters as BigInts and returns the result as one. A failed call
throws a `BoneFailure` carrying the failure's code, message and source
location, read from the module's own description; the runner catches it and
leaves the host balance unchanged. Each call starts from a fresh heap, so the
instance stays usable after a failure.

Output:

```text
debit rejected: BONE-RUNTIME-ENSURE-VIOLATION at examples/wasm_account/main.bone:5:15: ensures contract was not satisfied; balance=500
zero credit: balance=500
credit: balance=625
overflow rejected: BONE-RUNTIME-INTEGER-OVERFLOW at examples/wasm_account/main.bone:6:12: checked Int64 arithmetic overflow; balance=9223372036854775807
recovery: balance=9223372036854775807
```

Assertions enforce these outcomes and make Node exit unsuccessfully on a
mismatch; the `programs_js_host` test runs this example in a Wasm build.
This example is not a production account or capability adapter.
