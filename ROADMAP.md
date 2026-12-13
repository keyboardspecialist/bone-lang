# Sol roadmap

## Goal: v0.1

Every program the interpreter runs also compiles to WebAssembly and behaves
identically, and the language has enough of a data layer to write small real
programs.

Concretely, v0.1 is done when:

- `sol build <package> -o out.wasm` and `sol run --wasm` work for the whole
  language the interpreter supports, including console output, arguments and
  configuration;
- the examples in `examples/` and the E6 conformance program run under both
  back ends with the same output;
- text can be built and inspected (concatenation, length, integer formatting),
  and there are list and map types with iteration;
- the fast test suite passes in the default and Wasm-enabled builds in CI.

## Work, in order

1. **Wasm backend from the typed IR** — see [docs/wasm-backend.md](docs/wasm-backend.md).
   Scalars and control flow, then aggregates and patterns, then capabilities and
   host imports, then generics and traits. Each step is checked against the
   interpreter by the program corpus.
2. **Retire the old pipeline.** Once the new backend covers what `sol emit-wasm`
   did, delete the MIR layers, the two old emitters and their tests.
3. **Data layer.** `Text` operations and integer formatting; `List` and `Map`
   with iteration; unwrapping distinct and refined values; validation that
   returns `Result` instead of failing.
4. **Language friction.** A call-site marker for `inout` arguments; evaluation
   of named arguments in written order; effectful callbacks; capability
   interfaces so one capability can stand in for another.
5. **Packaging.** Path dependencies between packages; a JavaScript host shim so
   built modules run in Node and browsers.

## Not in v0.1

Solver-backed proofs, ghost state, units, concurrency, protocols, transactions,
durable workflows, unsafe/FFI, a native backend, and the intent/patch tooling
described in the specification. The specification
(`docs/specification.typ`) describes the long-term language; the README lists
what is implemented.
