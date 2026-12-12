# Represented Wasm emission (provisional)

With a build configured with `SOL_ENABLE_WASM_BACKEND=ON`, emit a supported
package with a zero-parameter `@entry` returning `Int64`:

```sh
sol emit-wasm --represented tests/conformance/p44_guard_call/accept -o accept.wasm
```

The flag must immediately follow `emit-wasm`. Without it, emission remains
scalar; there is no automatic fallback. The represented backend accepts only
its supported, validated closures and uses finite default resource limits.
An unsupported package produces a diagnostic rather than an artifact. The
output must not already exist, including as a dangling symlink. A build with
the Wasm backend disabled reports that fact for either valid form.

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

This is an **unstable, provisional ABI**, not a host adapter or a stable
contract. The current import-free artifact exports one `sol.e1.*` function
with type `() -> i64`, `sol.memory.v1`, and mutable i32 globals
`sol.p43.failure_code.unstable` and `sol.p43.failure_site.unstable`. The
wrapper resets both globals on entry. A checked failure returns `0n` and
sets a nonzero code and one-based site referencing the existing
`sol.p43.provenance.v1` custom section. Panic-bearing artifacts may also
export unstable panic-detail globals. Neither site numbers nor the
provenance format should be treated as stable.
