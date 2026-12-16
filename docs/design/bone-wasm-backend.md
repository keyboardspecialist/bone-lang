# Design: a WebAssembly back end in Bone, and the bootstrap

Status: draft for the owner's approval. No compiler code depends on it yet.
ROADMAP, "Now: self-hosting", step 3.

## 1. Summary

- **Input:** a Bone port of the typed IR the C back end compiles
  (`include/bone/ir.h`, built by `src/ir.c`), not a new lowered IR. Bodies are
  trees of Bone enums; types, definitions, callables and locals are flat
  tables referred to by index. Building it is also where front-end stage 4
  (what `src/ir.c` checks) lives.
- **Output:** the back end writes the binary format itself: an encoder module
  (LEB128, sections, instructions) with no knowledge of Bone, and an emitter
  that ports `src/wasm_emit*.c` construct by construct onto it. The language
  already has what this needs (`Bytes`, `+=` in amortized constant time,
  hexadecimal literals, bit operations, `Directory.write_bytes`).
- **Compatibility:** the module keeps the current module interface (version 2,
  which extends version 1) and the WebAssembly 1.0 feature set with mutable
  globals. It is checked on the corpus by behavior (the expectations the C
  back end already meets) and by the `bone` custom section, equal apart from `frame_bytes`; the code
  sections are not compared.
- **Binaryen:** v1 drops the optimizer and the validator. Wasmtime validates
  every module it loads; the emitter computes `frame_bytes` itself, as today.
- **Bootstrap:** the C compiler builds stage 1, stage 1 builds stage 2, stage 2
  builds stage 3, and stage 2 must equal stage 3 byte for byte. It runs as
  CTest fixtures in the macOS Wasm job, each stage built once.

## 2. Input: which form the back end lowers from

The front end in Bone ends with `check_types` and `check_effects`, which
return diagnostics and the type of each expression and local, keyed by file
and span. The C back end does not compile the checked tree; it compiles
`BoneIr`, which `src/ir.c` builds after the checks. The IR carries what the
emitter reads and the tree does not: the resolved callable and dispatch
evidence of each call, intrinsic ids, places as a root and projections,
compound assignment and `for` already desugared, the obligations of each
callable in checking order, the recursion cycles and measures
(`src/ir_recursion.c`), and which expressions can assign to which locals
(`src/ir_writes.c`, "the IR answers this statically").

Options:

1. **Emit from the checked tree and its span-keyed tables.** No new data
   structure, but the emitter would re-derive every fact above while walking,
   which AGENTS.md rules out ("do not re-derive what a builder just built"),
   and its code would no longer correspond to the C emitter's, so the port
   could not be checked piece by piece.
2. **Port `BoneIr` to Bone** (recommended). The emitter, the interpreter and
   the C back end all agree on this form; the Wasm chapter of
   `docs/wasm-backend.md` is written against it; porting `src/wasm_emit*.c`
   becomes mechanical. It is not a new IR, so it does not anticipate the
   mid-level IR the roadmap leaves for after v0.1, nor the shared lowered
   form that comes with a second back end.
3. **A lowered IR of our own** (A-normal form or a stack-level form) between
   the two. It would pay off only with an optimizer or a second target, both
   after v0.1. Not now.

Shape of the port. The C IR is flat arrays referring by index; walking it
recursively in Bone needs a measure on every cycle, since an index is not a
part of its argument. So:

- expressions, statements, places and patterns are trees of enums and
  records, each node carrying its type id and span, so the emitter recurses
  on parts of its argument and needs no `decreases`, as `format.bone` does;
- types are interned in a table (`List<IrType>` plus a `Map` from type to id),
  so a type is an `Int64` id, compared by `==` and usable in instance keys;
- definitions, callables, locals, fields and variants stay flat tables, as in
  `resolved.bone`.

What is not ported: `local_use` and its validator (ROADMAP, Known gaps: the
moves it marks go under value semantics; the emitter computes last uses
itself, `src/wasm_emit_moves.c`), `bone_ir_callable_matches_requirement`
(slated for deletion), the validated-IR layer and the interpreter hooks.
Anything else in `src/ir.c` that only guards what the checker already
guaranteed is dropped rather than ported; the port records each such case in
its commit message.

The IR builder goes in `compiler/` (`ir.bone`, `lower*.bone`), after the
checks, and takes stage 4's IR-time checks (`BONE-TYPE-043` and the rest of
what `src/ir.c` reports) with it.

## 3. Output: writing the binary

**Encoder** (`compiler/wasm_encode.bone`, depends on nothing else in the
compiler): unsigned and signed LEB128 (`shift_right`, `bit_and`), names, the
section framing (id, size, contents), and one small function per instruction
used, `i64_add(inout code)`, `local_get(inout code, index)`,
`block(inout code, result)`. A function body is its own `Bytes`; a section is
built as `Bytes`, then written after its id and size. The module is the
concatenation of the sections in the standard order: type, import, function,
table, memory, global, export, element, code, data, then the custom section
`bone`.

**Indices.** Function types are interned by arity (every signature is
`(i64 × n) -> i64`), so a type index is known when first used. Static data
addresses, table slots and globals are assigned when first used; the heap
base and the initial memory size are written when the module is assembled,
since the global and memory sections come after the code is known. Function
indices are the exception: imports must take the lowest indices, and an import
is only discovered while some body is lowered (a module imports only the
operations its entry can reach). Each body therefore records the positions of
its `call` targets and writes each as a five-byte padded LEB128 (valid in the
binary format), patched with the final index during assembly. Table elements
are written at assembly from the same map.

**Emitter** (`compiler/wasm_*.bone`): the port of `src/wasm_emit*.c`, file for
file where that helps review: instances and the worklist, values and
equality, data routines, memory (allocator, retain, release, the dead stack),
moves, bodies, failures, the host interface and the entry. Binaryen builds
expression trees; the direct emitter writes in evaluation order, so the few
places where the C code builds an expression and uses it twice
(`BinaryenExpressionCopy`) or wraps it after the fact become `local.tee`
and `local.get` of a scratch local. A block's result type (`i64` or none) is
known from the IR's types. The runtime routines (`bone:alloc`,
`bone:text_append`, ...) are written with the same instruction functions, as
the C emitter writes them with Binaryen's builder; they cannot be Bone, which
has no pointers.

**Description:** the encoding half of `src/program_description.c`, from the
IR, written as the custom section `bone` exactly as `wasm_cli.c` appends it.

**Performance rule for the emitter.** Appending is constant time only when
the appended value is held once (`docs/wasm-backend.md`, In-place update). An
`inout` argument is written in place only when the call cannot fail. So the
emitter does not fail: an unsupported construct is recorded in its state, as
the parser records errors, and reported after emission. Each function body
being its own `Bytes` also bounds what the interpreter copies (it copies an
`inout` list once per call) to one function's code.

**What is missing.** Nothing in the language. In the host and the CLI:

- The compiler takes its output directory as a `Directory` root, `--dir=out=…`,
  and writes the module with `write_bytes`. Nothing needs a file outside a
  granted root.
- The prelude is read from a granted directory (`--dir=prelude=src`), as the
  front end does now; the C compiler embeds it.
- `bone run` takes at most 256 arguments, so the corpus is built in batches,
  as the front-end comparisons already run.
- No `bone build` that runs the Bone compiler; until there is one, the
  compiler is invoked as `bone run compiler.wasm --dir=… -- build PATH OUT`.
  That is open question 3.

## 4. Compatibility with the C back end

The module keeps everything a host may rely on (`docs/wasm-backend.md`,
Module interface): the exports and their kinds, the imports and their
signatures (only those reachable), the failure globals and codes, the entry
calling convention with `bone:argument`, the value representations, the
outcome objects, the heap reset at each entry call, the call-depth counter
and `bone_call_depth_limit`, the description, and the feature set
(WebAssembly 1.0 with exported mutable globals; no bulk memory, no multi-value,
no sign-extension operators), so `bone run module.wasm` and `host/bone.mjs`
run it unchanged.

What is compared, per corpus case, by `tests/programs/run.py` with a new
`--builder=compiler.wasm` that builds each case's program with the Bone
compiler once:

1. **Behavior:** each run's stdout, stderr, exit status and written files
   against the case's expectations, which are the ones the interpreter and the
   C back end meet. Step-limit runs stay `interpreter_only`, since fuel counts
   instructions.
2. **The description:** the `bone` custom section, decoded, equals the C
   back end's module of the same case. It is a deterministic function of the
   program (entry, parameter types, files and line starts) and the only part
   of the module a host reads besides imports and exports, so it must not
   drift. `frame_bytes` may differ and is excluded from the comparison.
3. **The interface:** the same import and export names and signatures.

The code itself is not compared: instruction choice, function order and
local numbering will differ. A case the Bone back end cannot compile yet goes
in `tests/programs/bone-backend-unsupported.txt`, which works like
`wasm-unsupported.txt` (each listed case must be rejected; the test fails
when one starts working, so entries are only removed) and is empty when
step 6 ends.

## 5. What Binaryen does today and what v1 does instead

| Binaryen today | v1 of the Bone back end |
| --- | --- |
| Builds expression trees and serializes them as stack code | Writes stack code in evaluation order (section 3) |
| Resolves names to indices, dedupes types, groups locals | Interning by arity, index patching, one local entry `n × i64` |
| Validates the generated module (an internal error if not) | No validator in the compiler. Wasmtime validates on load, so every corpus run validates its module; a module that does not validate fails the case |
| `-O`: `-O3`, shrink 0, inlining up to 40 expressions (3.5× on checked-arithmetic loops, 1.8× on recursive Fibonacci, 1.5 to 3× on the compiler) | None. `-O` is refused by the Bone compiler until there is an optimizer |
| `frame_bytes` input: locals after inlining | The emitter's own count, the same formula (`128 + 16 × slots` per frame); without inlining no extra term |

Stack depth was never Binaryen's: the emitter already bounds the frame from
parameters, locals and expression depth, and the host sizes its thread from
it. The direct writer keeps that, and the corpus's call-depth cases check it.

Optimization is the real loss. Cranelift compiles each function well but,
by default, does not inline across functions, which is what `-O` buys. v1 accepts the
loss and measures it (the compiler built by C with `-O` against the compiler
built by itself, on the front-end and bootstrap runs). The cheap first remedy
is in the emitter, not an optimizer: write checked arithmetic and the common
`bone:list_slot` path inline instead of calling a routine. A real optimizer is
the mid-level IR of "After v0.1".

## 6. Bootstrap

Stages:

- **Stage 1:** the C compiler builds `compiler/` (`bone build -O`, the
  existing `compiler_module` fixture). Front end in Bone, back end in Bone,
  compiled through Binaryen.
- **Stage 2:** stage 1 builds `compiler/`. Its code now comes from the Bone
  back end.
- **Stage 3:** stage 2 builds `compiler/`.

**Fixed point:** stage 2 and stage 3 are byte-equal. Stage 1 differs from
both (another back end, and optimized). Stage 2 = stage 3 says that the
compiler as compiled by the Bone back end computes what the compiler as
compiled by the C back end computes, on the largest program there is. It
needs the compiler to be deterministic, which Bone gives: no clock, no
randomness, maps in insertion order, directory entries ordered by name.

**In CI:** three CTest fixtures in a Wasm build, each built once:
`compiler_module` (stage 1, exists), `compiler_stage2` and `compiler_stage3`,
then `compiler_fixed_point` compares the two files. The corpus comparison
(section 4) and the front-end comparisons use **stage 2**, so the tests
exercise the compiler as it compiled itself, and nothing builds a program
twice: each case is built once by stage 2 and its runs reuse the module, in
parallel (`tests/bone_runs.py`). This runs in the macOS Wasm job, the only one
with Wasmtime. The fixed point and the corpus are in the fast suite if stage
2 and stage 3 together build in under about 30 seconds; otherwise they are
labeled `slow`, which that job runs anyway.

Debugging aid, not a test: when the fixed point fails, build a corpus case
with stage 1 and stage 2 and diff the modules; they must be equal too, and
the first difference points at the miscompiled function.

## 7. Stages of work

Each stage is checked against the C back end on the corpus, as the front
end's were. Measured and recorded in `compiler/README.md` at each stage: how
many cases build and agree, and the build time.

1. **IR.** Port `BoneIr` and its builder, with front-end stage 4. Check: the
   stage-4 diagnostics agree with the C compiler on the corpus and its altered
   copies; and for every case the C compiler builds, the description encoded
   from the Bone IR equals the C module's `bone` section (this
   exercises entry selection, parameter types and the file table without a
   back end).
2. **Encoder and the scalar core.** The encoder and a back end for `Int64`,
   `Bool`, `()`, checked arithmetic, comparisons, `if`, `match` on enums
   without payload, loops, calls, contracts, refinements, the call-depth
   counter, failure globals and the entry with `bone:argument` for scalars.
   Check: every case that uses only these agrees (section 4); the rest are on
   the unsupported list.
3. **Memory and data.** Allocator, size classes, shapes, retain and release,
   last uses, records, tuples, enums with payloads, text, bytes, lists, maps
   and their hash index, in-place update, structural equality and hashing,
   `for` and quantifiers. Check: the data cases agree, and the memory stress
   cases (`memory_*`, `tests/stress/memory/`) stay within the limit.
4. **Failure, capabilities and function values.** `fail`, `try`, `recover`,
   rendering an unhandled failure, host imports and outcome objects, dispatch
   units, interfaces, function values, the table, lambdas, refined entry
   arguments. Check: the unsupported list is empty; `examples/` build and run
   as in the C back end; `programs_js_host` passes on the Bone-built modules.
5. **Bootstrap.** Stage 2 and 3, the fixed point, the CI fixtures; the
   front-end comparisons switch to stage 2. Check: the fixed point holds and
   every existing compiler test passes on stage 2.
6. **Speed.** Measure stage 1 against stage 2 on building the compiler and on
   `tests/stress/memory/`; inline checked arithmetic and list indexing if the
   gap matters. Check: the same corpus, faster.

`bone test --wasm` (one module exporting every test, a false test explained
by the interpreter) is not in v1: the corpus has 14 test-command cases, and
the explanation relies on the C interpreter. See open question 4.

## 8. Open questions for the owner

1. Is porting `BoneIr` (trees for bodies, tables for the rest) the input you
   want, rather than emitting from the checked tree? It also decides that
   front-end stage 4 builds the IR.
2. May v1 ship without an optimizer, refusing `-O`, and accept slower code
   (up to about 3× on arithmetic loops) until the emitter inlines the hot
   routines? Or must stage 2 match stage 1's speed before the bootstrap counts?
3. How is the Bone compiler run as `bone build` after the bootstrap: does
   the C `bone` binary embed a compiler module and run it (the C code left
   being the host, `bone run module.wasm`), or does `bone build` stay C until
   the CLI moves to Bone?
4. After the bootstrap, how does `bone test` explain a false test without the
   C interpreter: a value printer compiled into the module, or not at all?
5. How is stage 1 obtained once the C compiler is only a benchmark: keep
   building it with the C compiler and Binaryen, or commit a seed
   `compiler.wasm` to the repository (as Zig commits `zig1.wasm`) so that a
   build needs only Wasmtime? A seed would also allow the Linux Wasm CI job
   that Binaryen's Linux release blocks today.
6. Should the Bone back end keep WebAssembly 1.0 only, or may it use bulk
   memory (`memory.copy`, `memory.fill`) and sign-extension operators, which
   every current engine supports but which would change the interface's
   stated feature set?
7. Is an equal `bone` section (apart from `frame_bytes`) the right
   interface check, or should only behavior be compared?
