# Represented Wasm emission (provisional)

With a build configured with `SOL_ENABLE_WASM_BACKEND=ON`, emit a supported
package with an `@entry` returning `Int64` and either no parameters or one
or two owned `Int64` parameters:

```sh
sol emit-wasm --represented tests/conformance/p44_guard_call/accept -o accept.wasm
sol emit-wasm --represented tests/represented_emit_cli/runtime_input -o input.wasm
sol emit-wasm --represented tests/represented_emit_cli/runtime_threshold -o threshold.wasm
```

The flag must immediately follow `emit-wasm`. Without it, emission remains
scalar; there is no automatic fallback. The represented backend accepts only
its supported, validated closures and uses finite default resource limits.
Nonnullary entries do not require an enum match; their complete closures must
still satisfy the represented backend's validation and supported operations.
An unsupported package produces a diagnostic rather than an artifact. The
output must not already exist, including as a dangling symlink. A build with
the Wasm backend disabled reports that fact for all valid forms.

The following Node example inspects and calls the emitted fixture (Node must
support Wasm `i64`/BigInt):

```sh
node --experimental-wasm-bigint - accept.wasm <<'JS'
const fs = require('fs');
const m = new WebAssembly.Module(fs.readFileSync(process.argv[2]));
console.log('imports:', WebAssembly.Module.imports(m).length);
const f = WebAssembly.Module.exports(m).filter(e => e.kind === 'function');
const e = new WebAssembly.Instance(m).exports;
const result = e[f[0].name]();
console.log('result, code, site:', result,
  e['sol.p43.failure_code.unstable'].value,
  e['sol.p43.failure_site.unstable'].value);
JS
```

For this fixture the observations are zero imports and `42n 0 0`. The
`decline` fixture returns `7n 0 0`; `divide_zero` returns `0n` with failure
code `3` and a positive site rather than trapping.

For `input.wasm`, call the exported entry with a BigInt: one instance can be
reused for `2n`, `4n`, `0n`, `2n`, yielding respectively `42n`, `7n`, `0n`
with code `3`, and `42n`. Each invocation resets the failure globals and
per-entry resource counters.

For `threshold.wasm`, pass two BigInts in source order. On one instance,
`(8n, 2n)`, `(8n, 8n)`, `(2n, 2n)`, `(8n, 0n)`, `(8n, 2n)` return
`4n`, `7n`, `7n`, `0n` with code `3`, and `4n`; success clears the packet.

This is an **unstable, provisional ABI**, not a host adapter or a stable
contract. The current import-free artifact exports one `sol.e1.*` function
with type `() -> i64`, `(i64) -> i64`, or `(i64, i64) -> i64`,
`sol.memory.v1`, and mutable i32 globals
`sol.p43.failure_code.unstable` and `sol.p43.failure_site.unstable`. The
wrapper resets both globals on entry. A checked failure returns `0n` and
sets a nonzero code and one-based site referencing the existing
`sol.p43.provenance.v1` custom section. Panic-bearing artifacts may also
export unstable panic-detail globals. Neither site numbers nor the
provenance format should be treated as stable.
