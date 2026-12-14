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

- **Domain types** — nominal records and enums, tuples, distinct types and
  refined types with a checked predicate.
- **Value semantics** — data is copied and aggregates are immutable; mutation
  is local to `var` bindings and `inout` parameters. There are no reference
  values, lifetimes or destructors.
- **Effects and capabilities** — effects are inferred locally and declared on
  public functions; imports grant names, never authority.
- **Failure as an effect** — a function declares `fails<E>`, raises with
  `fail`, and callers mark the call with `try` and may `recover`, by error
  pattern, by binding a whole error (`other: AccountError`), or with an arm
  for the call's result. The guards of a `fails { … when … }` contract
  (`AccountError.frozen when account.frozen`) say when it fails and make it
  fail on entry, so the body does not repeat them
  ([docs/failure.md](docs/failure.md)):

  ```sol
  let paid = try withdraw(account, 50) recover {
      frozen => 0
      overdrawn(short) => 50 - short
  }
  ```
- **Contracts** — `requires`, `ensures` and `old(...)` are checked at run time.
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
./build/sol check tests/valid.sol                # type, effect and ownership checks
./build/sol test examples/expense_policy         # run authored tests
./build/sol fmt --check tests/valid.sol          # canonical formatting
./build/sol contracts examples/expense_policy    # declarations without bodies
./build/sol contracts --targets examples/expense_policy  # with identities and fingerprints
./build/sol diff old-package new-package         # contract delta between two versions
./build/sol show examples/expense_policy expense_policy.policy::decide  # one declaration
./build/sol patch --dry-run <package> change.patch      # apply a patch addressed to declarations
./build/sol merge <base> <ours> <theirs> -o merged      # three-way merge by declaration
./build/sol inspect tests/valid.sol              # JSON view of the checked program (debugging aid)
```

With the Wasm backend enabled (here in `build-wasm`):

```sh
./build-wasm/sol build examples/game_of_life -o life.wasm   # write a Wasm module
./build-wasm/sol run --wasm examples/game_of_life           # compile and run it
./build-wasm/sol run --wasm -O examples/game_of_life        # the same, optimized by Binaryen
./build-wasm/sol test --wasm examples/expense_policy        # authored tests in Wasm
```

A directory is a package: all `.sol` files in it are compiled together.
`sol merge-file` is the single-file form of `sol merge`, for use as a git merge
driver ([docs/merging.md](docs/merging.md)).

Programs to read:

- [examples/game_of_life](examples/game_of_life) — loops, arithmetic, console output
- [examples/expense_policy](examples/expense_policy) — records, enums, contracts, authored tests
- [examples/unit_price_recovery](examples/unit_price_recovery) — refined types and failure
- [tests/conformance/e6](tests/conformance/e6) — a three-module program using most of the language

## What is implemented

| Area | Status |
| --- | --- |
| Values | `Int64`, `Bool`, `Text` (literals and equality only), `()`, records, enums, tuples, distinct and refined types; `Option` as an ordinary enum in the prelude |
| Control | `if`, `match` with exhaustive nested patterns and guards, `while`, `loop`, `panic`, `require … else`, `unreachable` |
| Failure | `fails<E>` effects, `fail`, `try`, `recover` with error patterns, whole-error bindings and a success arm, inferred errors for private functions, unhandled-failure reporting |
| Abstraction | first-order generics over data, traits with one bound per parameter, function values as callbacks |
| Mutation | `var` locals, field assignment, `borrow` and `inout` parameters; capabilities and function values are move-only |
| Effects | inferred and declared effect rows, capabilities, capability wrappers |
| Contracts | `requires`, `ensures`, `old`, `fails` guards (`error when condition`) and error patterns, refinement predicates and contracts on capability operations, all checked at run time; `invariant` and `decreases` are accepted but not yet checked |
| Hosting | console output, program arguments, explicit configuration values, `--i64` scalar entry points |
| Contract tools | `sol contracts`, `sol diff`, `sol show`, `sol patch`, `sol merge`, `sol merge-file` |
| WebAssembly | the whole language above: `sol build` writes a module, `sol run --wasm` and `sol test --wasm` execute through it with the same output as the interpreter (optional backend; see [docs/feature-status.md](docs/feature-status.md) for the differences in limits) |

Not implemented yet: text operations, `List` and `Map` with `for` loops,
capability interfaces, run-time checking of `invariant` and `decreases`,
evidence status per contract clause, package dependencies, closures. The current compiler also
still accepts exact `handle … with` handlers, which the specification removes
once capability interfaces exist (its Appendix B). Contracts
are checked at run time, so they establish a property for the executions that
ran, not for all executions; static proof is not planned.

## Documentation

| Document | Contents |
| --- | --- |
| [ROADMAP.md](ROADMAP.md) | What v0.1 means and the order of work |
| [docs/specification.typ](docs/specification.typ) | Language specification (Typst source; [PDF](Sol_Programming_Language_Design_Specification_v0.3.pdf)). Describes the language as decided and the implementation status of each feature |
| [docs/ai-native-workflow-notes.pdf](docs/ai-native-workflow-notes.pdf) | The contract-centered development workflow Sol is aiming at |
| [docs/failure.md](docs/failure.md) | Failure as an effect and the prelude `Option`, as implemented, with the settled rules and diagnostics |
| [docs/merging.md](docs/merging.md) | Declaration-level merging with `sol merge` and `sol merge-file` |
| [docs/wasm-backend.md](docs/wasm-backend.md) | Design and ABI of the Wasm backend |
| [docs/wasm-toolchain.md](docs/wasm-toolchain.md) | Binaryen and Wasmtime setup |
| [docs/feature-status.md](docs/feature-status.md) | Feature support in the interpreter and the Wasm backend |
| [tests/README.md](tests/README.md) | Running and writing tests |
| [AGENTS.md](AGENTS.md) | How to work on this repository |

Sol draws on contract and refinement systems (Eiffel, Dafny, SPARK), effect
systems (Koka), object capabilities (E, Pony), and ML-family data types.
