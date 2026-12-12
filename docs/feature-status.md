# Language feature status

**Snapshot: December 12, 2026, at `71d6f9f`.** This is not a live cursor or a
claim of equivalence. The interpreter column means execution, not just
typechecking. MIR lowering or policy representation does not imply evaluator
execution. Public Wasm means the opt-in scalar CLI, not a stable ABI.

| Feature | Interpreter / `sol run` | MIR / evaluator | Public scalar Wasm |
| --- | --- | --- | --- |
| Core values | `Int64`, `Bool`, `Text`, Unit, records, enums, tuples, distinct/refined types, `Option`/`Result` in a bounded subset. | E6 bodies lower to CFG MIR; evaluator handles supported values. | `Int64`/`Bool`/Unit internally; no general aggregate or Text interface. |
| Patterns and guards | Exhaustive recursive patterns and pure guards execute. | Lowered patterns; evaluator subject to its supported subset. | No general represented or guarded-match support through the CLI. |
| Control and checks | Branches, loops, checked arithmetic, `panic`, `require`; reached `unreachable` fails defensively. | CFG and bounded evaluation; failure and cleanup modeled. | Scalar CFG/loops and checked operations; bounded statement guard with `unreachable` fallback. |
| Ownership and `inout` | Moves, borrows and checked mutation; source-defined `inout` writes back on success, not at host operations or top-level entries. | Contracted `inout`: direct internal function with one `inout Int64` formal, Unit result, no snapshots, and a whole owned caller local; writeback only on success. | No general public `inout` interface or contracted `inout` support. |
| Generics, traits, callbacks | Bounded first-order generics, coherent traits and structural callbacks. | Bounded concrete planning; evaluator rejects some runtime-produced closures. | Ordinary internal scalar calls; no general callback or trait interface. |
| Effects, handlers, hosting | Exact lexical handlers; bounded console, arguments and explicit configuration, no ambient filesystem or network. | Host and handler policies represented, not a general production executor. | Import-free modules; no host or capability adapter. |
| Contracts and refinements | Callable `requires`, `ensures`, entry-state `old` and direct refined construction are runtime checked; loop obligations are proof-only. | Predicate and cleanup representation; bounded evaluation, including contracted `inout`. | Narrow scalar pre/postconditions, short-circuit AND/OR, one supported composition and helper call, or an `old(formal)` postcondition; not arbitrary combinations or general refinements. |
| Scalar I/O | Pure entries can use one or two `--i64=VALUE` inputs and return `Int64`; private mode excludes `--config` and `--`. | Internal evaluator, not the `sol run` pipeline. | Entry returns `Int64` with zero, one or two owned `Int64` parameters; `i64` and failure globals are provisional. |
| Build and artifacts | `sol run` interprets source; it does not build an artifact. | Internal owners are not a public build interface. | Backend must be enabled; `emit-wasm` writes a new file without replacement. No reproducible `sol build` yet. |

The **private represented** emitter covers bounded aggregates, places and
callbacks. Its [match guard call](wasm-guard-calls.md) is a narrow exception.
See the
[account example](../examples/wasm_account/README.md) and
[Wasm toolchain](wasm-toolchain.md) for restrictions and configuration; older
prose there is historical where superseded by this snapshot.

## In progress and open

Explicit `emit-wasm --represented` and a scalar `requires` combined with an
`old` postcondition are in progress, **not shipped in this snapshot**. P4.4
still has runtime-check, cleanup and handler work; P4.5's host adapter and P5's
reproducible `sol build` and differential conformance remain open. Formal BR1
validation and R06 are paused, not failed features. See [TODO](../TODO.md)
for roadmap context.
