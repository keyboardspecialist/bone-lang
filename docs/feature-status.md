# Language feature status

Sol has two ways to execute a checked program: the reference interpreter
(`sol run`, `sol test`) and the Wasm backend (`sol build`, `sol run --wasm`,
`sol test --wasm`; only in a build with `SOL_ENABLE_WASM_BACKEND=ON`). Both
execute the same typed IR and support the same language; the program corpus in
`tests/programs/` checks that they give identical stdout, stderr and exit
status. The specification
([docs/specification.typ](specification.typ)) gives the status of every
feature of the language; the roadmap ([ROADMAP.md](../ROADMAP.md)) gives the
order of work.

| Feature | Interpreter | Wasm backend |
| --- | --- | --- |
| Values: `Int64`, `Bool`, `Text` (literals and equality), `()`, records, tuples, enums, distinct and refined types | yes | yes |
| Control: `if`, `match` with nested patterns and guards, `while`, `loop`, `panic`, `require … else` | yes | yes |
| Value semantics: copies, `var` and place assignment, `borrow` and `inout` parameters, move-only capabilities and function values | yes | yes |
| Generics, traits, function values | yes | yes (monomorphized) |
| Capabilities, effect rows, capability wrappers | yes | yes |
| Contracts: `requires`, `ensures`, `old`, refinement predicates, contracts on capability operations, checked at run time | yes | yes |
| `invariant` and `decreases` | declared, not checked | declared, not checked |
| Hosting: console output, program arguments, `--config` values, `--i64` entry values | yes | yes |
| Authored tests | `sol test` | `sol test --wasm` |
| Build artifact | none | `sol build` writes a module; ABI in [wasm-backend.md](wasm-backend.md) |
| Optimization | none | `-O` on `sol build`, `sol run --wasm` and `sol test --wasm` runs Binaryen's optimizer; same behavior |

Agreed and being implemented: failure as an effect (`fails<E>`, `fail`, `try`,
`recover`, `fails { … when … }`) and `Option` as an ordinary prelude enum
([failure.md](failure.md)). Planned: text operations, `List` and `Map` with
`for` loops, capability interfaces, checking `invariant` and `decreases`.

Still accepted by both back ends but scheduled for removal (specification,
Appendix B): the built-in `Option` and `Result` with `?` and `success =>` /
`failure =>` postconditions, `region` and `modify` blocks, uninitialized `var`,
`open enum`, the `edition` line, `function Type.name` declarations, exact
`handle … with` handlers (once capability interfaces exist),
`unreachable because { … }`, and named arguments out of declaration order.

## Differences

- **`--max-steps`** counts interpreter steps in the interpreter. With `--wasm`
  it is enforced with engine fuel at a fixed rate per step, so a runaway
  program stops at a different point and the failure is reported at the entry
  point rather than at the expression that exhausted the budget.
- **Value and text budgets.** The interpreter's value-count and text-size
  limits have no Wasm counterpart. Exhausting the module's memory is the Wasm
  equivalent; it is reported as `VALUE_LIMIT` ("Wasm memory limit exceeded")
  without a source location.
- **`--max-depth`** behaves the same in both back ends.

See also the [account example](../examples/wasm_account/README.md), which
calls a built module from Node, and [Wasm toolchain setup](wasm-toolchain.md).
