# Language feature status

Sol has two ways to execute a checked program: the reference interpreter
(`sol run`, `sol test`) and the Wasm backend (`sol build`, `sol run --wasm`,
`sol test --wasm`; only in a build with `SOL_ENABLE_WASM_BACKEND=ON`). Both
execute the same typed IR and support the same language; the program corpus in
`tests/programs/` checks that they give identical stdout, stderr and exit
status. The roadmap ([ROADMAP.md](../ROADMAP.md)) lists what the language does
not have yet.

| Feature | Interpreter | Wasm backend |
| --- | --- | --- |
| Values: `Int64`, `Bool`, `Text`, `()`, records, tuples, enums, `Option`, `Result`, distinct and refined types | yes | yes |
| Control: `if`, `match` with nested patterns and guards, `while`, `loop`, `?`, `panic`, `require`, `unreachable` | yes | yes |
| Ownership: moves, `borrow` and `inout` parameters | yes | yes |
| Generics, traits, function values | yes | yes (monomorphized) |
| Capabilities, effects, lexical handlers | yes | yes |
| Contracts: `requires`, `ensures`, `old`, refinement predicates checked at run time | yes | yes |
| `invariant` and `decreases` | declared, not checked | declared, not checked |
| Hosting: console output, program arguments, `--config` values, `--i64` entry values | yes | yes |
| Authored tests | `sol test` | `sol test --wasm` (recompiles the module for every test) |
| Build artifact | none | `sol build` writes a module; ABI in [wasm-backend.md](wasm-backend.md) |
| Optimization | none | `-O` on `sol build`, `sol run --wasm` and `sol test --wasm` runs Binaryen's optimizer; same behavior |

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
