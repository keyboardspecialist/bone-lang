# Language feature status

Bone runs a checked program one way: the compiler in Bone, which `bone`
embeds, builds a WebAssembly module, and `bone run` and `bone test` run it
with Wasmtime; `bone build` writes it to a file. The program corpus in
`tests/programs/` checks the stdout, stderr and exit status of every case
against its expected outputs. The specification
([docs/specification.typ](specification.typ)) gives the status of every
feature of the language; the roadmap ([ROADMAP.md](../ROADMAP.md)) gives the
order of work.

Not implemented, and left out of the data layer
([data-layer.md](data-layer.md), "Not in this step"):
interpolation, sets and other library algorithms beyond `map`, `filter`,
`fold` and `sort_by`, methods called with a dot, floating point.

`bone contracts --evidence` runs functions on the calls their tests make and on
generated inputs (specification, "Evidence status"), and `bone diff` runs those
a change reaches in both versions ("`bone diff`"). The contract check and
behavior comparison of `bone patch`, which is to do the same, are not supported
yet ("`bone patch`").

A run is bounded by a step limit (`--max-steps`, a step being one unit of
Wasmtime fuel), a call-depth limit (`--max-depth`) and a memory limit
(`--max-memory`); the specification's "Execution limits" gives them. Built
modules also run in Node.js and browsers through the JavaScript host
`host/bone.mjs` ([wasm-backend.md](wasm-backend.md), "JavaScript host"), which
has no step or memory limit. See also the
[account example](../examples/wasm_account/README.md), which calls a built
module from Node through it, and [Wasm toolchain setup](wasm-toolchain.md).
