# Sol

**Explicit intent, safe implementation, reliable change.**

Sol is an experimental programming language and a C17 compiler for it. The
language makes assumptions that usually live in conventions explicit in the
source: what a value means, who may mutate it, which effects a function can
have, and which authority it was given to perform them.

The aim is contract-based programs: a declaration's types, effects,
capabilities and contracts should say what the code means compactly enough that
an agent or a reviewer can work from them instead of reading the implementation.

Sol is not production-ready. The interpreter runs the whole implemented
language, and the optional WebAssembly backend compiles all of it with the same
behavior. See [ROADMAP.md](ROADMAP.md).

## A taste

```sol
module run.console

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> } {
    console.write("hello")
    console.write(" world\n")
}
```

The entry point receives console authority as a parameter; nothing in the
program can write to the console without being handed that capability. The
`effects` row says which operations the function may perform and on which
capability.

- **Domain types** — nominal records and enums, tuples, `Option`/`Result`,
  distinct types and refined types with a checked predicate.
- **Ownership** — values are moved, or passed as `borrow`/`inout` parameters;
  there are no reference values and no lifetimes to annotate.
- **Effects and capabilities** — effects are inferred locally and declared on
  public functions; imports grant names, never authority.
- **Contracts** — `requires`, `ensures` and `old(...)` are checked at run time.
- **Tooling** — a canonical formatter, structured diagnostics, stable
  identities for top-level declarations and JSON inspection output.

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
./build/sol check tests/valid.sol                # type, effect and ownership checks
./build/sol test examples/expense_policy         # run authored tests
./build/sol fmt --check tests/valid.sol          # canonical formatting
./build/sol effects tests/valid.sol              # effect summary
./build/sol contracts examples/expense_policy    # declarations without bodies
./build/sol inspect tests/valid.sol              # JSON view of the checked program
```

With the Wasm backend enabled (here in `build-wasm`):

```sh
./build-wasm/sol build examples/game_of_life -o life.wasm   # write a Wasm module
./build-wasm/sol run --wasm examples/game_of_life           # compile and run it
./build-wasm/sol run --wasm -O examples/game_of_life        # the same, optimized by Binaryen
./build-wasm/sol test --wasm examples/expense_policy        # authored tests in Wasm
```

A directory is a package: all `.sol` files in it are compiled together.

Programs to read:

- [examples/game_of_life](examples/game_of_life) — loops, arithmetic, console output
- [examples/expense_policy](examples/expense_policy) — records, enums, contracts, authored tests
- [examples/unit_price_recovery](examples/unit_price_recovery) — refined types and `Result`
- [tests/conformance/e6](tests/conformance/e6) — a three-module program using most of the language

## What is implemented

| Area | Status |
| --- | --- |
| Values | `Int64`, `Bool`, `Text` (literals and equality only), `()`, records, enums, tuples, distinct and refined types, `Option`, `Result` |
| Control | `if`, `match` with exhaustive nested patterns and guards, `while`, `loop`, `?` propagation, `panic`, `require` |
| Abstraction | first-order generics, traits with one bound per parameter, function values as callbacks |
| Ownership | moves, `borrow` and `inout` parameters, partial moves, definite initialization |
| Effects | inferred and declared effect rows, capability provenance, lexical handlers |
| Contracts | `requires`, `ensures`, `old`, refinement predicates, all checked at run time |
| Hosting | console output, program arguments, explicit configuration values |
| WebAssembly | the whole language above: `sol build` writes a module, `sol run --wasm` and `sol test --wasm` execute through it with the same output as the interpreter (optional backend; see [docs/feature-status.md](docs/feature-status.md) for the differences in limits) |

Not implemented yet: collections, text operations, floating point, closures,
package dependencies, static proof of contracts. Runtime checks establish a
property for the executions that ran, not for all executions.

## Documentation

| Document | Contents |
| --- | --- |
| [ROADMAP.md](ROADMAP.md) | What v0.1 means and the order of work |
| [docs/specification.typ](docs/specification.typ) | Language design specification (Typst source; [PDF](Sol_Programming_Language_Design_Specification_v0.2.pdf)). Describes the long-term language, not only what is implemented |
| [docs/ai-native-workflow-notes.pdf](docs/ai-native-workflow-notes.pdf) | The contract-centered development workflow Sol is aiming at |
| [docs/failure.md](docs/failure.md) | Design for failure as an effect, replacing the built-in `Result` and `Option` (not implemented yet) |
| [docs/wasm-backend.md](docs/wasm-backend.md) | Design and ABI of the Wasm backend |
| [docs/wasm-toolchain.md](docs/wasm-toolchain.md) | Binaryen and Wasmtime setup |
| [docs/feature-status.md](docs/feature-status.md) | Feature support in the interpreter and the Wasm backend |
| [schemas/README.md](schemas/README.md) | `sol inspect` output format |
| [tests/README.md](tests/README.md) | Running and writing tests |
| [AGENTS.md](AGENTS.md) | How to work on this repository |

Sol draws on refinement and contract systems (F\*, Dafny, SPARK), ownership and
capability systems (Rust, Pony) and effect systems (Koka).
