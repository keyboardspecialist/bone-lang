# Language feature status

**Snapshot: December 12, 2026, at `51f9580`.** This is not a live cursor or a
claim of equivalence. The interpreter column means execution, not just
typechecking. MIR lowering or policy representation does not imply evaluator
execution. Public Wasm means CLI emission, not a stable ABI.

| Feature | Interpreter / `sol run` | MIR / evaluator | Public Wasm |
| --- | --- | --- | --- |
| Core values | `Int64`, `Bool`, `Text`, Unit, records, enums, tuples, distinct/refined types, `Option`/`Result` in a bounded subset. | E6 bodies lower to CFG MIR; evaluator handles supported values. | Scalar `Int64`/`Bool`/Unit internally; explicit represented mode adds bounded Text, aggregates and sums, not a general value ABI. |
| Patterns and guards | Exhaustive recursive patterns and pure guards execute. | Lowered patterns; evaluator subject to its supported subset. | Explicit represented mode supports bounded patterns and the tested single-helper match guard. |
| Control and checks | Branches, loops, checked arithmetic, `panic`, `require`; reached `unreachable` fails defensively. | CFG and bounded evaluation; failure and cleanup modeled. | Scalar CFG/loops and checked operations; bounded statement guard with `unreachable` fallback. |
| Ownership and `inout` | Moves, borrows and checked mutation; source-defined `inout` writes back on success, not at host operations or top-level entries. | Contracted `inout`: direct internal function with one `inout Int64` formal, Unit result, no snapshots, and a whole owned caller local; writeback only on success. | No general public `inout` interface or contracted `inout` support. |
| Generics, traits, callbacks | Bounded first-order generics, coherent traits and structural callbacks. | Bounded concrete planning; evaluator rejects some runtime-produced closures. | Ordinary internal scalar calls; no general callback or trait interface. |
| Effects, handlers, hosting | Exact lexical handlers; bounded console, arguments and explicit configuration, no ambient filesystem or network. | Host and handler policies represented, not a general production executor. | Import-free modules; no host or capability adapter. |
| Contracts and refinements | Callable `requires`, `ensures`, entry-state `old` and direct refined construction are runtime checked; loop obligations are proof-only. | Predicate and cleanup representation; bounded evaluation, including contracted `inout`. | Narrow scalar pre/postconditions and short-circuit AND/OR; one limited contract pair allows a helper. A separate call-free, two-input entry pairs `requires { x >= 0 }` with `ensures { result >= old(x) }`, capturing `x` only after the precondition passes. No general refinements. |
| Scalar I/O | Pure entries can use one or two `--i64=VALUE` inputs and return `Int64`; this mode excludes `--config` and `--`. | Internal evaluator, not the `sol run` pipeline. | `Int64` result; default scalar mode accepts zero to two owned `Int64` inputs, represented mode takes none. Failure globals are provisional. |
| Build and artifacts | `sol run` interprets source; it does not build an artifact. | Internal owners are not a public build interface. | Backend must be enabled; `emit-wasm` writes a new file without replacement. No reproducible `sol build` yet. |

See [represented CLI usage](represented-wasm-cli.md), the bounded
[match guard call](wasm-guard-calls.md), the [account example](../examples/wasm_account/README.md),
and [Wasm toolchain setup](wasm-toolchain.md).

## Still open

P4.4 still has runtime-check, cleanup and handler work. P4.5's host adapter and
P5's reproducible `sol build` and differential conformance remain open.
Formal BR1 validation and R06 are paused, not failed features.
See [TODO](../TODO.md) for roadmap context.
