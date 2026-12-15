# Sol

**Explicit intent, safe implementation, reliable change.**

Sol is an experimental programming language and a C17 compiler for it. The
language makes assumptions that usually live in conventions explicit in the
source: what a value means, who may mutate it, which effects a function can
have, and which authority it was given to perform them.

The aim is contract-based programs: a declaration's types, effects,
capabilities and contracts should say what the code means compactly enough that
an agent or a reviewer can work from them instead of reading the implementation.
The contract tools show a package's contract surface, report a change as a
contract delta, and patch and merge code by declaration.

Sol is not production-ready. The interpreter runs the whole implemented
language, and the optional WebAssembly backend compiles all of it with the same
behavior. See [ROADMAP.md](ROADMAP.md).

## A taste

```sol
module run.console

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> } {
    console.write("hello")
    console.write(" world\n")
}
```

The entry point receives console authority as a parameter; nothing in the
program can write to the console without being handed that capability.
`Console` and `Configuration`, the capabilities `sol run` supplies, are
declared in the standard prelude, so programs use them without declaring
them. The
`effects` row says which operations the function may perform and on which
capability. The entry point's other parameters are the program's inputs: each
takes one program argument, given after `--`, as a value of its type
(`sol run invoice.sol -- 7200 "Point { x = 1, y = 2 }"`), and a final
`List<Text>` parameter takes the rest.

- **Domain types** — nominal records and enums, tuples, distinct types and
  refined types with a checked predicate; `.value` reads the underlying
  value, and a refined type can name the error a validating `try Type(x)`
  or `try value with { … }` fails with. `order with { total = 0 }` is a copy
  of a record with some fields changed, so a contract can say what stays the
  same.
- **Data** — text with concatenation, length, ordering and integer
  conversion; `List<T>` and insertion-ordered `Map<K, V>` with literals,
  indexing and `for` loops that need no termination measure
  ([docs/data-layer.md](docs/data-layer.md)):

  ```sol
  function tally(words: List<Text>) -> Map<Text, Int64>
  effects { pure }
  ensures { sum (_, n) in result { n } == length(words) }
  {
      var counts: Map<Text, Int64> = [:]
      for word in words {
          counts[word] = match get(counts, word) {
              some(n) => n + 1
              none => 1
          }
      }
      return counts
  }
  ```
- **Value semantics** — data is copied and aggregates are immutable; mutation
  is local to `var` bindings and `inout` parameters, and a call marks each
  argument it may change: `withdraw(inout account, 50)`, or
  `inout counter.bump()` for a method whose receiver is `inout`. There are no
  reference values, lifetimes or destructors.
- **Effects and capabilities** — effects are inferred locally and declared on
  public functions; imports grant names, never authority. A capability whose
  operations have no bodies is an interface, and `capability FixedClock: Clock
  { … }` implements it in Sol, so a test substitutes behavior by passing a
  different capability.
- **Failure as an effect** — a function declares `fails<E>`, raises with
  `fail`, and callers mark the call with `try` and may `recover`, by error
  pattern, by binding a whole error (`other: AccountError`), or with an arm
  for the call's result. The guards of a `fails { … when … }` contract
  (`AccountError.frozen when account.frozen`) say when it fails and make it
  fail on entry, so the body does not repeat them
  ([docs/failure.md](docs/failure.md)):

  ```sol
  let paid = try withdraw(inout account, 50) recover {
      frozen => 0
      overdrawn(short) => 50 - short
  }
  ```
- **Contracts** — `requires`, `ensures` and `old(...)` are checked at run
  time, and the quantifiers `all`, `any`, `count` and `sum` let them state
  properties of whole lists and maps:

  ```sol
  function total(prices: List<Int64>) -> Int64
  effects { pure }
  requires { all price in prices { price >= 0 } }
  ensures { result == sum price in prices { price } }
  {
      var running = 0
      for price in prices {
          running += price
      }
      return running
  }
  ```
- **Tooling** — a canonical formatter, structured diagnostics, stable
  identities for top-level declarations, and contract tools: `sol contracts`,
  `sol diff`, `sol show`, `sol patch`, `sol merge` and `sol merge-file`.

## Build

Requires a C17 compiler, CMake and Ninja on a POSIX system; tests need
Python 3. (CMake 3.17.1 is known not to work with recent Apple Clang; use a
current CMake.)

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build
ctest --test-dir build -LE slow -j 8
```

The Wasm backend is optional and needs Binaryen and Wasmtime; see
[docs/wasm-toolchain.md](docs/wasm-toolchain.md).

## Use

```sh
./build/sol run tests/run_cli/console.sol        # prints "hello world"
./build/sol run examples/unit_price_recovery -- 1000 4   # arguments bind to the entry's parameters
./build/sol check tests/valid.sol                # type, effect and ownership checks
./build/sol test examples/expense_policy         # run authored tests
./build/sol fmt --check tests/valid.sol          # canonical formatting
./build/sol contracts examples/expense_policy    # declarations without bodies
./build/sol contracts --targets examples/expense_policy  # with identities and fingerprints
./build/sol contracts --evidence examples/expense_policy # with whether each contract held when run
./build/sol contracts --evidence --seed 7 examples/expense_policy  # the same on other generated inputs; a broken contract is shown with a shrunk input
./build/sol diff old-package new-package         # how the contracts changed, whether the new code honors them and behaves as before on the calls the tests make and on generated inputs, and source where that leaves a question
./build/sol show examples/expense_policy expense_policy.policy::decide  # one declaration
./build/sol patch --dry-run <package> change.patch      # apply a patch addressed to declarations; reports the contract delta and whether the patched functions honor their contracts and behave as before, and rejects a patch that newly breaks a contract
./build/sol merge <base> <ours> <theirs> -o merged      # three-way merge by declaration
./build/sol inspect tests/valid.sol              # JSON view of the checked program (debugging aid)
```

With the Wasm backend enabled (here in `build-wasm`):

```sh
./build-wasm/sol build examples/game_of_life -o life.wasm   # write a Wasm module
./build-wasm/sol run life.wasm                              # run the module as built (it carries no source)
./build-wasm/sol run --wasm examples/game_of_life           # compile and run it
./build-wasm/sol run --wasm -O examples/game_of_life        # the same, optimized by Binaryen
./build-wasm/sol test --wasm examples/expense_policy        # authored tests in Wasm
```

A built module also runs in Node.js or a browser through
[host/sol.mjs](host/sol.mjs), one dependency-free ES module:

```js
import { instantiate, SolFailure } from './host/sol.mjs';
const program = await instantiate(bytes, { configuration: { mode: 'test' } });
const status = program.run([42n, 'text']);   // Console output goes to stdout
```

`run` takes JavaScript values for the entry point's data parameters and throws
a `SolFailure` with the code, message and source location `sol run` reports
([docs/wasm-backend.md](docs/wasm-backend.md), "JavaScript host").

A directory is a package: all `.sol` files in it are compiled together. A
file imports public declarations of another module by name, one per line or
grouped: `use bank.account.{Account, State, withdraw}`. A package depends on
other packages by path in a manifest, `sol.package`, at its root, one line per
dependency: `dependency ledger = "../ledger"`. Their modules are then reached
with the dependency's name first: `use ledger.book.Account`. Only the root
package's tests run and only its files are formatted; dependencies are compiled
in ([tests/programs/package_dependencies](tests/programs/package_dependencies)
is an example).
`sol merge-file` is the single-file form of `sol merge`, for use as a git merge
driver ([docs/merging.md](docs/merging.md)).

Programs to read:

- [examples/game_of_life](examples/game_of_life) — a board as a list of lists, `for` loops, quantifiers in contracts, console output
- [examples/ledger](examples/ledger) — text, lists, maps, `for` loops, quantifiers in contracts, and a `fails<E>` path for bad input that the entry point recovers from
- [examples/expense_policy](examples/expense_policy) — records, enums, contracts, authored tests
- [examples/unit_price_recovery](examples/unit_price_recovery) — refined types and failure
- [tests/conformance/e6](tests/conformance/e6) — a three-module program using most of the language

## What is implemented

| Area | Status |
| --- | --- |
| Values | `Int64`, `Bool`, `Text`, `()`, records and record update (`with`), enums, tuples, distinct and refined types (`.value`, `fails E` for a validating `try`); `Option` as an ordinary enum in the prelude |
| Data | text `+`, `+=`, ordering, `length`, `to_text`, `to_int`; `List<T>` and `Map<K, V>` in the prelude with literals, indexing, `get`, `remove`, `keys`, `length` and value equality, updated in place when that cannot be observed |
| Control | `if`, `match` with exhaustive nested patterns, `Int64` and `Text` literal patterns (`0`, `-1`, `"add"`) and guards, variant tests (`shape is circle(_)`, `command is "add"`), `while`, `loop`, `for` over lists, maps and ranges, `panic`, `require … else`, `unreachable` |
| Failure | `fails<E>` effects, `fail`, `try`, `recover` with error patterns, whole-error bindings and a success arm, inferred errors for private functions, unhandled-failure reporting |
| Modules | multi-file modules, `public` and `private`, `use` of one declaration or a group of one module's declarations, import cycles, path dependencies between packages (`sol.package`), with implementations kept in the package of their trait or type |
| Abstraction | first-order generics over data, traits with one bound per parameter, copyable function values |
| Mutation | `var` locals, assignment to fields, elements and map entries, `borrow` and `inout` parameters; capabilities and bound capability operations are move-only |
| Effects | inferred and declared effect rows, capabilities, capability interfaces implemented in Sol (dynamic dispatch, contracts binding every implementation), capability wrappers |
| Contracts | `requires`, `ensures`, `old`, quantifiers (`all`, `any`, `count`, `sum`), `fails` guards (`error when condition`) and error patterns, refinement predicates, contracts on capability operations, implementation methods and trait methods (a trait method's clauses bind every implementation), loop `invariant` and `decreases` clauses, and `decreases` measures on recursive functions and methods, all checked at run time |
| Hosting | console output, explicit configuration values, and program arguments as typed entry-point parameters of any data type |
| Contract tools | `sol contracts`, `sol diff`, `sol show`, `sol patch`, `sol merge`, `sol merge-file` |
| WebAssembly | the whole language above: `sol build` writes a module, `sol run --wasm` and `sol test --wasm` execute through it with the same output as the interpreter, and `host/sol.mjs` runs it in Node.js and browsers (optional backend; see [docs/feature-status.md](docs/feature-status.md) for the differences in limits) |

Not implemented yet: closures, and text slicing, searching, splitting and
interpolation. Contracts
are checked at run time, so they establish a property for the executions that
ran, not for all executions; static proof is not planned.

## Documentation

| Document | Contents |
| --- | --- |
| [ROADMAP.md](ROADMAP.md) | What v0.1 means and the order of work |
| [docs/specification.typ](docs/specification.typ) | Language specification (Typst source; [PDF](Sol_Programming_Language_Design_Specification_v0.3.pdf)). Describes the language as decided and the implementation status of each feature |
| [docs/ai-native-workflow-notes.pdf](docs/ai-native-workflow-notes.pdf) | The contract-centered development workflow Sol is aiming at |
| [docs/failure.md](docs/failure.md) | Failure as an effect and the prelude `Option`, as implemented, with the settled rules and diagnostics |
| [docs/data-layer.md](docs/data-layer.md) | Text operations, `List`, `Map`, `for`, quantifiers, `.value`, refined `fails` and copyable function values, as implemented, with the settled rules |
| [docs/merging.md](docs/merging.md) | Declaration-level merging with `sol merge` and `sol merge-file` |
| [docs/wasm-backend.md](docs/wasm-backend.md) | Design of the Wasm backend and the stable interface of built modules |
| [docs/wasm-toolchain.md](docs/wasm-toolchain.md) | Binaryen and Wasmtime setup |
| [docs/feature-status.md](docs/feature-status.md) | Feature support in the interpreter and the Wasm backend |
| [tests/README.md](tests/README.md) | Running and writing tests |
| [AGENTS.md](AGENTS.md) | How to work on this repository |

Sol draws on contract and refinement systems (Eiffel, Dafny, SPARK), effect
systems (Koka), object capabilities (E, Pony), and ML-family data types.
