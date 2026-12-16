# Design: a WebAssembly back end in Bone, and the bootstrap

Status: decided by the owner on 2026-12-16, except section 10. No compiler
code depends on it yet. ROADMAP, "Now: self-hosting", step 3.

## 1. Decisions

Each decided by the owner on 2026-12-16:

1. **Input:** `BoneIr` is ported to Bone and is the back end's input.
   Building it is the first stage of the back end (section 2).
2. **Optimizer:** deferred. The first version ships without one; speed is
   not a bootstrap condition for now (section 6, open question 1).
3. **`bone build` after the bootstrap:** the C `bone` binary embeds the Bone
   compiler's module and runs it; the C code remains as the host (section 8).
4. **`bone test`** explains a false test with a value printer compiled into
   the module (section 8).
5. **Stage 1 comes from a seed** `compiler.wasm` committed to the repository,
   as Zig commits `zig1.wasm`, so a build needs only Wasmtime (section 7).
6. **WebAssembly features:** the back end uses the current standard where it
   pays. Section 4 says what is adopted when: the first version uses the
   WebAssembly 2.0 feature set, as module interface version 3; tail calls and
   exception handling come later, measured; GC, typed function references
   and memory64 not now, for the reasons given there.
7. **Interface check:** until the bootstrap, the `bone` custom section is
   compared with the C back end's byte for byte, apart from `frame_bytes`;
   both back ends write version 3 (section 5). After the bootstrap, behavior
   is the reference.

## 2. Input: `BoneIr` in Bone

The front end in Bone ends with `check_lowering` (`compiler/lowering.bone`),
which runs every check the C compiler makes up to and including IR lowering:
types, effects, contracts, dropped values, ownership and recursion
(`compiler/README.md`, stage 4, done). It returns diagnostics and the type of
each expression and local, keyed by file and span; it builds no IR. The C
back end compiles `BoneIr`, which carries what the emitter reads and the
checked tree does not: the resolved callable and dispatch evidence of each
call, intrinsic ids, places as a root and projections, compound assignment
and `for` desugared, each callable's obligations in checking order, its
recursion cycle and, for a lambda on a cycle, `lambda_predecessors`, and
which expressions can assign to which locals (`src/ir_writes.c`).

Emitting from the checked tree would re-derive all of this while walking,
which AGENTS.md rules out, and would lose the construct-by-construct
correspondence with `src/wasm_emit*.c` that makes the port reviewable. A new
lowered IR would pay off only with an optimizer or a second target. So the IR
is ported, and it is not a new IR: it anticipates neither the mid-level IR of
"After v0.1" nor the shared form a second back end brings.

**Shape.** The C IR is flat arrays referring by index; walking it recursively
in Bone would need a measure on every cycle, since an index is not a part of
its argument. So expressions, statements, places and patterns are trees of
enums and records, each node with its type id and span, and the emitter
recurses on parts of its argument without `decreases`, as `format.bone`
does. Types are interned in a table (`List<IrType>` and a `Map` from type to
id), so a type is an `Int64` id usable in instance keys. Definitions,
callables, locals, fields and variants stay flat tables, as in
`resolved.bone`.

**Builder** (`compiler/ir.bone`, `compiler/lower*.bone`): runs after
`check_lowering` succeeds and reports nothing itself; every user-facing check
is already in stage 4. It reuses what the checks computed: the call graph
and components of `recursion.bone` give each callable's `cycle`. Two facts
no Bone check needs yet are added there: `lambda_predecessors`, and whether a
lambda lies on a cycle of lambdas alone, which `compiler/README.md` lists as
not ported. `ir_writes.c` becomes a walk of the tree.

**Not ported:** `local_use` and its validator (ROADMAP, Known gaps; the
emitter computes last uses itself, `src/wasm_emit_moves.c`),
`bone_ir_callable_matches_requirement`, the validated-IR layer, the
interpreter's hooks, and anything in `src/ir.c` that only guards what the
checks already guarantee; each such omission is named in its commit message.

## 3. Output: writing the binary

**Encoder** (`compiler/wasm_encode.bone`, depending on nothing else in the
compiler): unsigned and signed LEB128, names, section framing, and one small
function per instruction used (`i64_add(inout code)`, `local_get(inout code,
index)`, `memory_copy(inout code)`). A function body is its own `Bytes`; the
module is the sections in standard order, then the custom section `bone`.

**Indices.** Function types are interned by arity (every signature is `(i64
× n) -> i64`). Static data, table slots and globals are assigned on first
use; the heap base and initial memory size are written at assembly. Imports
must take the lowest function indices but are discovered while bodies are
lowered, so each body records the positions of its `call` targets, written
as five-byte padded LEB128 (valid in the binary format), and assembly
patches the final indices and writes the table elements from the same map.

**Emitter** (`compiler/wasm_*.bone`): the port of `src/wasm_emit*.c`, file
for file where that helps review: instances and the worklist; values,
equality and hashing, including the walks over recursive types on a stack in
linear memory (`bone:equal_walk`, `bone:hash_walk`, `bone:render_walk`);
data routines; memory (allocator, retain, release, the dead stack); last
uses; bodies, contracts and measures, including the `bone.cycle.N.*` globals
of lambdas on cycles; failures and rendering; dispatch units and the host
interface; the entry and the refinement checks of its arguments. Where the C
code reuses a Binaryen expression (`BinaryenExpressionCopy`), the direct
writer uses `local.tee` and `local.get` of a scratch local. Runtime routines
are written with the same instruction functions; Bone has no pointers.

**Description:** the encoding half of `src/program_description.c`, from the
Bone IR, written as `wasm_cli.c` appends it.

**Performance rule.** An `inout` argument is written in place only when the
call cannot fail, so the emitter does not fail: an unsupported construct is
recorded in its state, as the parser records errors, and reported after
emission. One `Bytes` per function bounds what an interpreter run copies.

**Host and CLI needs.** The compiler writes through a `Directory` root and
`write_bytes`, and reads the prelude from a granted root, as the front end
does. `bone run` takes at most 256 arguments, so the corpus is built in
batches, as the front-end comparisons already are.

## 4. WebAssembly features

The current standard is WebAssembly 3.0 (published 2025-09-17): memory64,
multiple memories, GC, typed function references, tail calls, exception
handling (`exnref`), relaxed SIMD, a deterministic profile and custom
annotation syntax. WebAssembly 2.0 added bulk memory, sign-extension,
multi-value, non-trapping float-to-int, reference types and SIMD128. Modules
today use WebAssembly 1.0 with mutable globals (`BinaryenFeatureMVP() |
BinaryenFeatureMutableGlobals()`, `src/wasm_emit.c`).

| Feature | Wasmtime 49.0.1 | Chrome | Firefox | Safari | Node | Decision |
| --- | --- | --- | --- | --- | --- | --- |
| Bulk memory | yes | 75 | 79 | 15 | 12.5 | v1, used |
| Sign-extension | yes | 74 | 62 | 14.1 | 12.0 | v1 set |
| Multi-value | yes | 85 | 78 | 13.1 | 15.0 | v1 set |
| Non-trapping float-to-int | yes | 75 | 64 | 15 | 12.5 | v1 set |
| Reference types | yes | 96 | 79 | 15 | 17.2 | v1 set |
| SIMD128 | yes | 91 | 89 | 16.4 | 16.4 | v1 set, used later |
| Tail calls | yes, ran | 112 | 121 | 18.2 | 20.0 | later |
| Exception handling (`exnref`) | yes, ran | 137 | 131 | 18.4 | 24.15 | later, needs the spec |
| Typed function references | yes, ran | 119 | 120 | 18 | 22.0 | only with GC |
| GC | yes, ran | 119 | 120 | 18.2 | 22.0 | not now (open q. 2) |
| Memory64 | yes, ran | 133 | 134 | flag only | 24.0 | later (open q. 3) |
| Multiple memories | yes | 120 | 125 | no | 22.0 | no use |
| Relaxed SIMD | yes | 114 | 145 | flag only | 21.0 | no |
| Extended constant expressions | yes | 114 | 112 | 17.4 | 21.0 | when useful |
| Branch hinting (not 3.0) | flag | 137 | flag | 16 | flag | with an optimizer |
| Wide arithmetic (not 3.0) | yes | flag | flag | flag | flag | no |

**Verified:** each Wasmtime cell, by validating a module that uses the
feature against the Wasmtime 49.0.1 C API library in `.deps` with a default
`wasm_config_t`, as `src/wasm_host.c` creates it (it adds only fuel and stack
sizes); "ran" means the module also instantiated and returned the right
result with fuel on (macOS x86-64). Custom page sizes were rejected by
default. The C API build compiles in the DRC and null collectors only
(`wasmtime/conf.h`). **Not verified:** the browser and Node versions, which
come from the webassembly.org feature table (`features.json`, read
2026-12-16), not from running those engines; and the statements below about
collection timing and memory64 bounds checks, which come from engine
documentation, not from measurement.

**v1: module interface version 3, the WebAssembly 2.0 feature set.** A
module may use any WebAssembly 2.0 feature. The Bone back end uses bulk
memory from the start: `memory.copy` replaces `bone:copy_bytes` and the copy
loops of lists, one-level copies and appends, and `memory.fill` empties the
free-list heads at entry. Nothing else in the interface changes; the version
does, because the interface states the feature set a host engine needs. Every
engine above runs it, so `bone run`, `host/bone.mjs` and browsers lose
nothing. SIMD128 is in the set so that later work on text search, UTF-8
validation and hashing (ROADMAP step 4, real tools) needs no new version.

**Tail calls: later.** The language has no tail-call guarantee, and the
call-depth counter counts every Bone call, as the interpreter does; a body's
epilogue (`ensures`, releases, leaving the depth) runs after its last call,
so few Bone calls are tail calls. Inside the module, the table entry of a
plain function value (a depth check, then the body, which leaves the depth)
could `return_call` the body, shrinking `frame_bytes` for programs with
function values. A small gain, after the bootstrap. Proper tail calls in the
language would be a specification decision.

**Exception handling: later, and it needs a specification change.** The
specification says no Wasm exception handling is used. With it, `fail`
becomes `throw` of one tag carrying the error type, value and span, and `try
... recover` a `try_table`; the test of `bone.pending` after every call that
can fail goes away, and a failed call writes nothing back to `inout` places
by construction. But most functions own references to release, a depth to
leave, measure globals to restore or `fails` lines to check on the way out,
so they keep a handler (`catch_all_ref`, clean up, `throw_ref`) where today
they have a failure exit. The gain is the happy path of fallible calls;
throwing may cost more than branching in loops that recover often
(`memory_recover_churn`). Measured after the bootstrap. Runtime errors stay
traps with the failure globals and the tag is not exported, so the module
interface changes only in its feature set.

**GC: not adopted.** Four decided things stand against it. (1) In-place
update is decided as "a reference count of one" in both back ends
(specification, Representation and in-place update); GC references carry no
count, so appending to a list or text held once would need a static
uniqueness analysis and, where that fails, a copy, turning linear loops
quadratic. (2) "In Wasm every value is one 64-bit slot" (ROADMAP, Decisions
taken): GC values are references and `Int64` does not fit `i31ref`, so values
would be boxed or every slot typed per instance. (3) The module interface
places arguments and outcome objects in linear memory with `bone_alloc`; a
JavaScript host cannot build GC structs, so the module would export
constructors and readers and `host/bone.mjs` would be rewritten. (4) The
memory limit becomes the engine's GC heap limit: exhausting it is a trap
without a failure code rather than `VALUE_LIMIT`, and when it happens depends
on collection timing. What GC would buy is real: no allocator, counts, dead
stack or free lists, and records, tuples and enums map onto immutable
structs. It is open question 2.

**Typed function references: only with GC.** A function value lives in
linear memory as `[table index][receiver]`; a `funcref` cannot be stored
there, so `call_ref` would need a `table.get` first and gain nothing over
`call_indirect`. With GC a closure becomes a struct holding `(ref $f)` and
its environment.

**Memory64: later.** The 1 GiB limit is not wasm32's: it is the default
maximum the emitter writes (16,384 pages), and a 32-bit memory may grow to 4
GiB (open question 3). Memory64 would remove the `i32.wrap_i64` before every
access, since values are already `i64`, but Safari has it only behind a
flag, the web caps it at 16 GiB, and engines cannot elide its bounds checks
with guard pages as they do for 32-bit memories. Its time comes with a
program that needs more than 4 GiB.

**No:** relaxed SIMD, whose results may differ between engines, against
Bone's determinism; wide arithmetic, flagged in every browser; multiple
memories, which nothing here needs. The deterministic profile matters when
`Float64` arrives (NaN bits); branch hinting belongs to an optimizer.

**Host changes for version 3:** `src/program_description.c` reads versions 1
to 3 and `host/bone.mjs` adds 3 to `VERSIONS`; neither needs anything else.
`docs/wasm-backend.md` (Module interface) states the feature set and engine
minimums, and the specification's WebAssembly section, which records the
interface version, changes with the owner's agreement.

## 5. Compatibility and the interface check

The module keeps everything a host may rely on apart from the feature set:
exports and their kinds, imports and their signatures (only those reachable),
failure globals and codes, the entry convention with `bone:argument`, value
representations, outcome objects, the heap reset per entry call, the
call-depth counter, `bone_call_depth_limit` and the description.

**The transition to version 3.** At the first stage, before the Bone back
end emits anything, the C back end moves to version 3 too: it enables
Binaryen's bulk-memory feature and writes 3. Its code need not use bulk
memory. The hosts accept 1 to 3 in the same change. So the two back ends
never describe modules differently, and the check stays exact.

Per corpus case, `tests/programs/run.py --builder=compiler.wasm` builds each
program with the Bone compiler once and reuses the module:

1. **Behavior:** stdout, stderr, exit status and written files against the
   case's expectations, which the interpreter and the C back end meet.
   Step-limit runs stay `interpreter_only`.
2. **Description, until the bootstrap:** the `bone` custom section equals the
   C back end's for the same case, byte for byte apart from `frame_bytes`. It
   is a deterministic function of the program (entry, offsets, result,
   parameter types, files, line table) and must not drift.
3. **Interface:** the same import and export names and signatures.

Code sections are not compared. A case the Bone back end cannot compile yet
goes in `tests/programs/bone-backend-unsupported.txt`, which works like
`wasm-unsupported.txt` (entries are only removed) and is empty before the
bootstrap. `programs_js_host` also runs on Bone-built modules.

After the bootstrap, behavior is the reference (AGENTS.md, ROADMAP): the
description comparison ends, and the format is checked by the hosts that
read it and the corpus that runs through them. A later version (tail calls,
exception handling) is then the Bone back end's alone.

## 6. Without Binaryen

| Binaryen today | Bone back end v1 |
| --- | --- |
| Builds expression trees, serializes stack code | Writes stack code in evaluation order |
| Resolves names, dedupes types, groups locals | Types by arity, patched call indices, one `n × i64` local entry |
| Validates the module | No validator: Wasmtime validates every module it loads, so every corpus run validates |
| `-O` (`-O3`, inlining up to 40 expressions) | None; `-O` refused until there is an optimizer |
| `frame_bytes` from locals after inlining | The emitter's own count, same formula (`128 + 16 × slots` per frame) |

Stack depth was never Binaryen's: the emitter bounds the frame and the host
sizes its thread from it; the call-depth cases check it.

Optimization is the loss: Binaryen's `-O` makes checked-arithmetic loops 3.5×
and recursive Fibonacci 1.8× faster, and the front end 1.5 to 3×. Cranelift
does not inline across functions. Decided: v1 accepts this; the loss is
measured (the compiler built by C with `-O` against the compiler built by
itself) and recorded, and the cheapest remedies are in the emitter: checked
arithmetic and the common `bone:list_slot` path written inline. A real
optimizer is open question 1.

## 7. Seed, bootstrap and CI

**First bootstrap**, with the C back end: the C compiler builds `compiler/`
(stage 1, `bone build -O`, the existing `compiler_module` fixture); stage 1
builds stage 2; stage 2 builds stage 3; stage 2 must equal stage 3 byte for
byte. Bone gives the determinism this needs: no clock, no randomness, maps in
insertion order, directory entries ordered by name. Stage 2 becomes the first
seed.

**Files.** `seed/compiler.wasm`, and `seed/source.sha256`, the digest of the
sources it was built from (every file of `compiler/` and `src/prelude.bone`,
sorted by path).

**Every build** (CMake, Wasmtime only): a `bone` without a compiler module
runs the seed on the current sources to build **A**; A builds **B**. B is the
module `bone` embeds (section 8): its behavior comes from the current sources
and its code from the current back end, so a back-end change ships without a
seed update.

**Checks:**

- **Fixed point:** B builds **C**, and B = C.
- **The seed reproduces itself:** when `seed/source.sha256` matches the
  current sources, A = seed.
- **Diverse double compiling**, while the C back end builds (macOS): stage 2
  of the C path equals B of the seed path. Two unrelated starting points
  converge on the same bytes, which a corrupted or tampered seed could not
  arrange.

**Updating the seed** (`scripts/update-seed.sh`): build A, B and C with the
current seed; require B = C; copy B to the seed and write the digest. A seed
update is a commit of its own holding only those two files, so anyone can
reproduce it by running the script. It is updated only when it must be: when
`compiler/` or the prelude needs a language feature or prelude function the
seed does not accept, or when the seed miscompiles the current sources. A new
feature therefore lands in two steps: implement it without using it in
`compiler/`, update the seed, then use it.

**Keeping history small.** The seed holds only the code and the `bone`
section. Measured: today's front-end module built with `-O` is 1.18 MB, 330
KB under gzip -9, about what git stores per version, since binaries delta
poorly; the whole compiler without an optimizer will be larger (measured at
stage 5). Plain git, no LFS, which would complicate clones and count against
GitHub quotas; updating only when required keeps this to a few updates per
release. Each seed commit states the seed's size.

**CI.** A new **Linux Wasm job** needs only Wasmtime's Linux C API archive,
so the blocker in ROADMAP (Binaryen's Linux release) no longer applies. It
needs the CMake option split in two: the Wasmtime host (`bone run
module.wasm`, running the seed) and the optional Binaryen emitter (the C back
end, kept as a benchmark). The Linux job builds A and B, checks the fixed
point and the seed, and runs the corpus and the front-end comparisons with B,
each case built once and its runs in parallel (`tests/bone_runs.py`). The
macOS Wasm job adds Binaryen: the C back end's corpus, the description check
until the bootstrap, and diverse double compiling. The fixed point is in the
fast suite if building A, B and C takes under about 30 seconds; otherwise it
is labeled `slow`, which both Wasm jobs run.

Debugging aid, not a test: when B ≠ C, build a corpus case with A and B and
diff the modules; the first difference points at the miscompiled function.

## 8. After the bootstrap: `bone build` and `bone test`

**`bone build`.** The C `bone` embeds B and runs it on the C host, granting
the package as a read-only root, the output directory as a root, and the
prelude as an in-memory read-only root (the C host gains in-memory roots, as
`host/bone.mjs` has). Diagnostics go to standard error as now. Wasmtime
compiles today's 1.18 MB front-end module in 0.33 s (measured, 16 cores), so
the build also embeds Wasmtime's serialized compilation of B
(`wasmtime_module_serialize`; deserializing it took 1 ms), and compiles B
when the engine refuses that. `bone run --wasm` and `bone test --wasm` build
in memory the same way, writing to an in-memory root.

**`bone test`.** The module of tests (one export per test, as today) explains
its own false tests, without the C interpreter. Each test's body is compiled
so that every top-level conjunct of its result is evaluated into a local, and
the operands of a conjunct that is a comparison too. When the result is
false, the module renders the first false conjunct's span and, for a
comparison, its operator and both operands, with the `bone:render:<type>`
helpers that render unhandled failures, and leaves the address of that `Text`
in an exported global `bone_test_explanation` (0 when the test passed). The
host prints it as `bone test` does now. The rendering must match the
interpreter's on the corpus's test-command cases, which the comparison checks
before the bootstrap. `bone build` never writes a module of tests, so this is
not part of the stable interface.

## 9. Stages of work

Each stage is checked against the C back end on the corpus, as the front
end's were, and `compiler/README.md` records how many cases build and agree,
and the build time.

1. **IR and version 3.** Port `BoneIr` and its builder, with
   `lambda_predecessors`; move the C back end and both hosts to version 3.
   Check: for every case the C compiler builds, the description encoded from
   the Bone IR equals the C module's `bone` section, which exercises entry
   selection, parameter types and the file table without a back end.
2. **Encoder and the scalar core.** `Int64`, `Bool`, `()`, checked
   arithmetic, comparisons, `if`, `match` on enums without payload, loops,
   calls, contracts, refinements, measures, the call-depth counter, failure
   globals and the entry with `bone:argument` for scalars.
3. **Memory and data.** Allocator, size classes, shapes, retain and release,
   last uses, records, tuples, enums with payloads, text, bytes, lists, maps
   and their index, in-place update, equality, hashing and their walks, `for`
   and quantifiers. Check also: the memory stress cases (`memory_*`,
   `tests/stress/memory/`) stay within the limit.
4. **Failure, capabilities and function values.** `fail`, `try`, `recover`,
   rendering, host imports and outcome objects, dispatch units, interfaces,
   function values, the table, lambdas and their cycle globals, refined entry
   arguments, and the test explanation. Check: the unsupported list is empty;
   `examples/` and `programs_js_host` pass on Bone-built modules.
5. **Bootstrap.** Stages 1 to 3, the first seed and its checks, the Linux Wasm
   job, `bone build` on the embedded module; the front-end comparisons switch
   to B. Check: the fixed point holds and every compiler test passes on B.
6. **Speed.** Measure stage 1 against B on building the compiler and on
   `tests/stress/memory/`; inline checked arithmetic and list indexing if the
   gap matters.

## 10. Open questions

1. **Optimizer.** When does speed become a requirement, and in what form:
   inlining in the emitter, a mid-level IR of our own ("After v0.1"), or a
   pass over the emitted code? Until then `-O` is refused by the Bone
   compiler, and the specification's sentence that `-O` runs Binaryen's
   optimizer describes only the C back end.
2. **Wasm GC.** Is it worth a later experiment? It would change three
   decisions (in-place update by count, one 64-bit slot per value, values
   placed in linear memory by the host) and the meaning of the memory limit,
   in exchange for deleting the allocator and reference counting. If so, as a
   second representation measured against the first, after the bootstrap.
3. **Memory limit.** Raise the default maximum from 1 GiB to the 4 GiB a
   32-bit memory allows? It needs no new feature; it changes how much memory
   a program may take before `VALUE_LIMIT`. Memory64 waits for a need beyond
   4 GiB, and for Safari.
4. **Exception handling and tail calls.** If the measurement after the
   bootstrap favors exception handling, the specification's "no Wasm
   exception handling is used" changes, and the interface version with it
   (engine minimums: Chrome 137, Firefox 131, Safari 18.4, Node 24.15).
   Should version 3 already allow tail calls and exception handling, so that
   adopting them later needs no new version, at the price of those higher
   minimums now?
5. **Other commands.** Which commands besides `build` and the `--wasm` runs
   move to the embedded compiler after the bootstrap (`check`, `fmt`,
   `inspect`, the interpreter's `bone run`), given that the C compiler stays
   only as a benchmark?
