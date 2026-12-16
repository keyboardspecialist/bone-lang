# Language feature status

Bone has two ways to execute a checked program: the reference interpreter
(`bone run`, `bone test`) and the Wasm backend (`bone build`, `bone run --wasm`,
`bone test --wasm`; only in a build with `BONE_ENABLE_WASM_BACKEND=ON`). Both
execute the same typed IR and support the same language; the program corpus in
`tests/programs/` checks that they give identical stdout, stderr and exit
status. The specification
([docs/specification.typ](specification.typ)) gives the status of every
feature of the language; the roadmap ([ROADMAP.md](../ROADMAP.md)) gives the
order of work.

| Feature | Interpreter | Wasm backend |
| --- | --- | --- |
| Values: `Int64`, `Bool`, `Text`, `()`, records, tuples, enums, distinct and refined types | yes | yes |
| Record update `base with { field = value }` | yes | yes |
| Text operations: `+`, `+=`, ordering by code point, `length`, `to_text`, `to_int`; byte offsets, `slice`, `find`, `matches_at`, `split`, `join`, `trim`, `replace`, `to_text_base`, `to_int_base`, `pad_start`, `ascii_upper`; `min`, `max`, `abs`, `clamp`; bit operations `bit_and`, `bit_or`, `bit_xor`, `bit_not`, `shift_left`, `shift_right`, `shift_right_logical` ([data-layer.md](data-layer.md)) | yes | yes |
| `Bytes`: literals with expected type `Bytes`, `bytes[i]`, `length`, `get`, `+`, `+=`, `slice`, `find`, `to_bytes`, `to_text`, equality, bytewise ordering, `for` and quantifiers, program arguments; code points of a text ([specification](specification.typ), Bytes) | yes | yes |
| `List<T>`: literals, `+`, `+=`, indexing as a place, `length`, `get`, `slice`, value equality | yes | yes (in-place update, [wasm-backend.md](wasm-backend.md)) |
| `Map<K, V>`: literals, insertion order, `m[k]` as a place, `get`, `remove`, `keys`, `length`, order-independent equality; hashed lookup | yes | yes |
| `for` over a list, bytes, a map or a range `a .. b`, without `decreases`, with a pattern in the header | yes | yes |
| Quantifiers `all`, `any`, `count`, `sum` over the same sources, in code and contracts | yes | yes |
| `.value` of distinct and refined values; refined types with `fails E` and `try Type(x)` | yes | yes |
| Control: `if`, `match` with nested patterns, `Int64` and `Text` literal patterns, alternatives `p | q`, `Int64` range patterns and guards, variant tests `e is pattern` and binding tests `e is some(x)` in conditions, `&&` chains and guards, destructuring `let` and `let … else`, `while`, `loop`, `panic`, `require … else`, `unreachable`; values dropped in statement position (a loop body, an `if` without `else` or a `()` function may end in a call that passes `inout` or has effects) | yes | yes |
| Failure: `fails<E>`, `fail`, `try`, `recover` (error patterns, whole-error bindings, a success arm), unhandled-failure reporting ([failure.md](failure.md)) | yes | yes |
| `Option` as an ordinary enum in the prelude | yes | yes |
| Value semantics: copies, initialized `var` and place assignment, `borrow` and `inout` parameters with the `inout` call-site marker, move-only capabilities and bound operations (no partial moves) | yes | yes |
| Generics over data, traits, copyable function values | yes | yes (monomorphized) |
| Lambdas `function(x: Int64) -> Int64 { … }` capturing values when created; prelude `map`, `filter`, `fold`, `sort_by` | yes | yes (environment object, [wasm-backend.md](wasm-backend.md)) |
| Capabilities, effect rows, capability wrappers | yes | yes |
| Capability interfaces: implementations in Bone, dispatch on the capability a value was built as, contracts binding every implementation | yes | yes |
| Contracts: `requires`, `ensures`, `old`, `fails` guards (`error when condition`, checked on entry) and error patterns, refinement predicates, contracts on capability operations, implementation methods and trait methods (binding every implementation), checked at run time | yes | yes |
| `invariant` and `decreases` on `while` and `loop`, and `decreases` on recursive functions and methods, checked at run time | yes | yes |
| Hosting: console output, `--config` values, program arguments bound to typed entry parameters | yes | yes (arguments parsed by the host from the module's description, passed through the `bone:argument` import; refined values checked by the module itself, in the interpreter's order) |
| Directories: `ReadDirectory`, `Directory`, `--dir=NAME=PATH`, `FileError` raised by the host, `subdirectory` and `read_only` minted by the host | yes | yes (the same C host code through `ReadDirectory.*` and `Directory.*` imports returning outcome objects; `host/bone.mjs` serves Node paths and `Map`s) |
| Authored tests; a false test names its first false conjunct and the operands of a false comparison | `bone test` | `bone test --wasm` (the report comes from evaluating the test again in the interpreter) |
| Build artifact | none | `bone build` writes a module; ABI in [wasm-backend.md](wasm-backend.md) |
| Optimization | none | `-O` on `bone build`, `bone run --wasm` and `bone test --wasm` runs Binaryen's optimizer; same behavior |

Not implemented, and left out of the data layer
([data-layer.md](data-layer.md), "Not in this step"):
interpolation, sets and other library algorithms beyond `map`, `filter`,
`fold` and `sort_by`, methods called with a dot, floating point.

## Differences

- **`--max-steps`** counts interpreter steps in the interpreter. With `--wasm`
  it is enforced with engine fuel at a fixed rate per step, so a runaway
  program stops at a different point and the failure is reported at the entry
  point rather than at the expression that exhausted the budget.
- **Value and text budgets.** The interpreter's value-count and text-size
  limits have no Wasm counterpart. Exhausting the module's memory is the Wasm
  equivalent; it is reported as `VALUE_LIMIT` ("memory limit exceeded") at
  the entry point.
- **`--max-memory`** sets a memory limit in MiB for both back ends: in Wasm on
  the module's memory, in the interpreter on what the value and text budgets
  count (a value as 8 bytes). The interpreter counts what a run builds and
  Wasm what it holds, so a run that builds more than the limit but holds less
  stops only in the interpreter; both report the failure at the entry point.
  Lists, maps and texts count against these budgets in the interpreter
  ([data-layer.md](data-layer.md), "Budgets"); in Wasm they use memory, which
  is freed by reference counting when the last reference goes, so a loop whose
  live values stay bounded runs in bounded memory.
- **Performance of collections.** Both back ends update lists, maps and text
  variables in place when no other holder can see it, by the same rule: the
  place alone holds the object (its reference count is one).
- **`--max-depth`** behaves the same in both back ends.
- **Deeply nested values.** The interpreter copies, compares and renders a
  value of any depth. In Wasm, equality and failure rendering recurse once per
  level on a stack sized from the call-depth limit, so a value several
  hundred thousand levels deep that a loop built can exhaust it, reported as
  an internal error ([wasm-backend.md](wasm-backend.md), "Limits").

Built modules run in Node.js and browsers through the JavaScript host
`host/bone.mjs` ([wasm-backend.md](wasm-backend.md), "JavaScript host"), which
has no step or host-call budget. See also the
[account example](../examples/wasm_account/README.md), which calls a built
module from Node through it, and [Wasm toolchain setup](wasm-toolchain.md).
