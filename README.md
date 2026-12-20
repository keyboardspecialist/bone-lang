# Bone

**Read the bones, not the body.**

*Bare bones. Hard guarantees.* Explicit intent, safe implementation, reliable
change.

Bone is an experimental programming language and a C17 compiler for it. The
language makes assumptions that usually live in conventions explicit in the
source: what a value means, who may mutate it, which effects a function can
have, and which authority it was given to perform them.

The aim is contract-based programs: a declaration's types, effects,
capabilities and contracts should say what the code means compactly enough that
an agent or a reviewer can work from them instead of reading the implementation.
The contract tools show a package's contract surface, report a change as a
contract delta, and patch and merge code by declaration.

Bone is not production-ready. The interpreter runs the whole implemented
language, and the optional WebAssembly backend compiles all of it with the same
behavior. See [ROADMAP.md](ROADMAP.md).

## A taste

```bone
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
`Console`, `ErrorConsole` (standard error), `Configuration`, and the
directories `ReadDirectory` and `Directory`, the capabilities `bone run`
supplies, are declared in the standard prelude, so programs use them without
declaring them. A directory is granted to the entry parameter it names
(`bone run tool.bone --dir=source=notes`); its paths cannot leave it, and
symbolic links below it are never followed. The
`effects` row says which operations the function may perform and on which
capability. The entry point's other parameters are the program's inputs: each
takes one program argument, given after `--`, as a value of its type
(`bone run invoice.bone -- 7200 "Point { x = 1, y = 2 }"`), and a final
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

  ```bone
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
  { … }` implements it in Bone, so a test substitutes behavior by passing a
  different capability.
- **Failure as an effect** — a function declares `fails<E>`, raises with
  `fail`, and callers mark the call with `try` and may `recover`, by error
  pattern, by binding a whole error (`other: AccountError`), or with an arm
  for the call's result. The guards of a `fails { … when … }` contract
  (`AccountError.frozen when account.frozen`) say when it fails and make it
  fail on entry, so the body does not repeat them
  ([docs/failure.md](docs/failure.md)):

  ```bone
  let paid = try withdraw(inout account, 50) recover {
      frozen => 0
      overdrawn(short) => 50 - short
  }
  ```
- **Contracts** — `requires`, `ensures` and `old(...)` are checked at run
  time, and the quantifiers `all`, `any`, `count` and `sum` let them state
  properties of whole lists and maps:

  ```bone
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
  identities for top-level declarations, and contract tools: `bone contracts`,
  `bone diff`, `bone show`, `bone patch`, `bone merge` and `bone merge-file`.

## Build

Requires a C17 compiler, CMake, Ninja and Wasmtime 49.0.1's C API on a
POSIX system; tests need Python 3. (CMake 3.17.1 is known not to work with
recent Apple Clang; use a current CMake.) `scripts/fetch-wasm-deps.sh`
downloads Wasmtime into `.deps/wasm`:

```sh
scripts/fetch-wasm-deps.sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DBONE_WASMTIME_ROOT="$PWD/.deps/wasm/wasmtime-49.0.1"
cmake --build build
ctest --test-dir build -j 8
```

The build bootstraps the compiler in Bone from `seed/compiler.wasm` and
embeds it in `bone`; see [docs/wasm-toolchain.md](docs/wasm-toolchain.md).

## Use

```sh
./build/bone run tests/run_cli/console.bone        # prints "hello world"
./build/bone run examples/unit_price_recovery -- 1000 4   # arguments bind to the entry's parameters
./build/bone check tests/valid.bone                # type, effect and ownership checks
./build/bone test examples/expense_policy         # run authored tests; a false one names its false part
./build/bone run examples/lexer -- "$(cat compiler/lexer.bone)" 1  # the Bone lexer of compiler/ counts its own tokens
./build/bone run examples/word_count --dir=source=docs  # lines, words and bytes of every file below a directory
./build/bone run examples/json --dir=source=tests/programs/example_json/files -- document.json  # formats JSON, or says where it is wrong
./build/bone fmt --check tests/valid.bone          # canonical formatting
./build/bone contracts examples/expense_policy    # declarations without bodies
./build/bone contracts --targets examples/expense_policy  # with identities and fingerprints
./build/bone contracts --evidence examples/expense_policy # with whether each contract held when run
./build/bone contracts --evidence --seed 7 examples/expense_policy  # the same on other generated inputs; a broken contract is shown with a shrunk input
./build/bone contracts examples/expense_policy expense_policy.policy::decide  # one function and the contracts it depends on
./build/bone contracts --calls examples/expense_policy expense_policy.policy::decide  # and the contracts of what its body calls
./build/bone diff old-package new-package         # how the contracts changed, whether the new code honors them and behaves as before on the calls the tests make and on generated inputs, and source where that leaves a question
./build/bone show examples/expense_policy expense_policy.policy::decide  # one declaration
./build/bone patch --dry-run <package> change.patch      # apply a patch addressed to declarations; reports the contract delta and whether the patched functions honor their contracts and behave as before, and rejects a patch that newly breaks a contract
./build/bone merge <base> <ours> <theirs> -o merged      # three-way merge by declaration
./build/bone inspect tests/valid.bone              # JSON view of the checked program (debugging aid)
```

WebAssembly:

```sh
./build/bone build examples/game_of_life -o life.wasm   # write a Wasm module
./build/bone run life.wasm                              # run the module as built (it carries no source)
./build/bone run --wasm examples/game_of_life           # compile and run it
./build/bone test --wasm examples/expense_policy        # authored tests in Wasm
```

A built module also runs in Node.js or a browser through
[host/bone.mjs](host/bone.mjs), one dependency-free ES module:

```js
import { instantiate, BoneFailure } from './host/bone.mjs';
const program = await instantiate(bytes, { configuration: { mode: 'test' } });
const result = program.run([42n, 'text']);   // Console output goes to stdout
const status = program.main([42n, 'text']);  // the exit status `bone run` would use
```

`run` takes JavaScript values for the entry point's data parameters and returns
the entry point's result, and `main` returns the exit status. Both throw a
`BoneFailure` with the code, message and source location `bone run` reports
([docs/wasm-backend.md](docs/wasm-backend.md), "JavaScript host").

A directory is a package: all `.bone` files in it are compiled together. A
file imports public declarations of another module by name, one per line or
grouped: `use bank.account.{Account, State, withdraw}`. A package depends on
other packages by path in a manifest, `bone.package`, at its root, one line per
dependency: `dependency ledger = "../ledger"`. Their modules are then reached
with the dependency's name first: `use ledger.book.Account`. Only the root
package's tests run and only its files are formatted; dependencies are compiled
in ([tests/programs/package_dependencies](tests/programs/package_dependencies)
is an example).
`bone merge-file` is the single-file form of `bone merge`, for use as a git merge
driver ([docs/merging.md](docs/merging.md)).

Programs to read:

- [examples/game_of_life](examples/game_of_life) — a board as a list of lists, `for` loops, quantifiers in contracts, console output
- [examples/ledger](examples/ledger) — text, lists, maps, `for` loops, a lambda passed to `sort_by`, quantifiers in contracts, and a `fails<E>` path for bad input that the entry point recovers from
- [examples/expense_policy](examples/expense_policy) — records, enums, contracts, authored tests
- [examples/unit_price_recovery](examples/unit_price_recovery) — refined types and failure
- [tests/conformance/e6](tests/conformance/e6) — a three-module program using most of the language

## What is implemented

| Area | Status |
| --- | --- |
| Literals | decimal and hexadecimal integers, character literals that are `Int64` code points (`'{'`, `'é'`, `'\u{1F600}'`), text with the escapes `\n \r \t \\ \" \'` and `\u{h}`, and raw text that may span lines (`R"(…)"`, `R"delim(…)delim"`) |
| Values | `Int64`, `Bool`, `Text`, `()`, records and record update (`with`), enums, tuples, distinct and refined types (`.value`, `fails E` for a validating `try`); `Option` as an ordinary enum in the prelude |
| Data | text `+`, `+=`, ordering, `length`, `to_text`, `to_int`, byte offsets, `slice`, `find`, `split`, `join`, `trim`, `replace`, `to_text_base`, `to_int_base`, `pad_start`, `ascii_upper`; `min`, `max`, `abs`, `clamp`, and the bit operations `bit_and`, `bit_or`, `bit_xor`, `bit_not`, `shift_left`, `shift_right`, `shift_right_logical`; code points; `Bytes` with literals, indexing, `+=`, `slice`, `find`, `to_bytes`, `to_text` and ordering; `List<T>` and `Map<K, V>` in the prelude with literals, indexing, `get`, `remove`, `keys`, `length` and value equality, updated in place when that cannot be observed |
| Control | `if`, `match` with exhaustive nested patterns, `Int64` and `Text` literal patterns (`0`, `-1`, `"add"`), alternatives (`red | green`), `Int64` ranges (`0 .. 10`, `'a' ..= 'z'`) and guards, variant tests (`shape is circle(_)`, `command is "add"`) and binding tests (`if get(xs, 0) is some(x) && x > 0 { … }`), destructuring `let (a, b) = pair` and `let some(x) = e else { … }`, `while`, `loop`, `for` over lists, maps and ranges, `panic`, `require … else`, `unreachable` |
| Failure | `fails<E>` effects, `fail`, `try`, `recover` with error patterns, whole-error bindings and a success arm, inferred errors for private functions, unhandled-failure reporting |
| Modules | multi-file modules, `public` and `private`, `use` of one declaration or a group of one module's declarations, import cycles, path dependencies between packages (`bone.package`), with implementations kept in the package of their trait or type |
| Abstraction | first-order generics over data, traits with one bound per parameter, copyable function values, lambdas that capture values when created, and the prelude's `map`, `filter`, `fold` and `sort_by` |
| Mutation | `var` locals, assignment to fields, elements and map entries, `borrow` and `inout` parameters; capabilities and bound capability operations are move-only |
| Effects | inferred and declared effect rows, capabilities, capability interfaces implemented in Bone (dynamic dispatch, contracts binding every implementation), capability wrappers |
| Contracts | `requires`, `ensures`, `old`, quantifiers (`all`, `any`, `count`, `sum`), `fails` guards (`error when condition`) and error patterns, refinement predicates, contracts on capability operations, implementation methods and trait methods (a trait method's clauses bind every implementation), loop `invariant` and `decreases` clauses, and `decreases` measures on recursive functions and methods, all checked at run time |
| Hosting | standard output and standard error, explicit configuration values, and program arguments as typed entry-point parameters of any data type |
| Contract tools | `bone contracts`, `bone diff`, `bone show`, `bone patch`, `bone merge`, `bone merge-file` |
| WebAssembly | the whole language above: `bone build` writes a module, `bone run --wasm` and `bone test --wasm` execute through it with the same output as the interpreter, freeing memory by reference counting as they run, and `host/bone.mjs` runs it in Node.js and browsers (see [docs/feature-status.md](docs/feature-status.md) for the differences in limits) |

Not implemented yet: text interpolation, and lambdas that use capabilities. Contracts
are checked at run time, so they establish a property for the executions that
ran, not for all executions; static proof is not planned.

## Documentation

| Document | Contents |
| --- | --- |
| [ROADMAP.md](ROADMAP.md) | What v0.1 means and the order of work |
| [docs/specification.typ](docs/specification.typ) | Language specification, v0.1 (Typst source; [PDF](Bone_Programming_Language_Design_Specification_v0.1.pdf)). Describes the language as decided and the implementation status of each feature; Appendix C lists the changes since the Sol specification v0.3 |
| [docs/ai-native-workflow-notes.pdf](docs/ai-native-workflow-notes.pdf) | The contract-centered development workflow Bone is aiming at |
| [docs/failure.md](docs/failure.md) | Failure as an effect and the prelude `Option`, as implemented, with the settled rules and diagnostics |
| [docs/data-layer.md](docs/data-layer.md) | Text operations, `List`, `Map`, `for`, quantifiers, `.value`, refined `fails` and copyable function values, as implemented, with the settled rules |
| [docs/merging.md](docs/merging.md) | Declaration-level merging with `bone merge` and `bone merge-file` |
| [docs/wasm-backend.md](docs/wasm-backend.md) | Design of the Wasm backend and the stable interface of built modules |
| [docs/wasm-toolchain.md](docs/wasm-toolchain.md) | Binaryen and Wasmtime setup |
| [docs/feature-status.md](docs/feature-status.md) | Feature support in the interpreter and the Wasm backend |
| [tests/README.md](tests/README.md) | Running and writing tests |
| [AGENTS.md](AGENTS.md) | How to work on this repository |

Bone draws on contract and refinement systems (Eiffel, Dafny, SPARK), effect
systems (Koka), object capabilities (E, Pony), and ML-family data types.
