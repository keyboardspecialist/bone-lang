# Design: a WebAssembly back end in Bone, and the bootstrap

Status: decided by the owner on 2026-12-16, including section 10. Stages 1 to
6 are done (section 9): `bone` embeds B, which the committed seed bootstraps,
and the C back end and Binaryen are deleted; stage 7 is next. ROADMAP, "Now:
self-hosting", step 3.

## 1. Decisions

Each decided by the owner on 2026-12-16:

1. **Input:** `BoneIr` is ported to Bone and is the back end's input.
   Building it is the first stage of the back end (section 2).
2. **Optimizer:** deferred until the language is feature complete; speed is
   not a bootstrap condition. Then either the back end emits an IR an
   optimizer can work on, which would also serve later targets, or it hands
   its output to Binaryen (sections 6 and 10).
3. **`bone build` after the bootstrap:** the C `bone` binary embeds the Bone
   compiler's module and runs it; the C code remains as the host (section 8).
4. **`bone test`** explains a false test with a value printer compiled into
   the module (section 8).
5. **Stage 1 comes from a seed** `compiler.wasm` committed to the repository,
   as Zig commits `zig1.wasm`, so a build needs only Wasmtime (section 7).
6. **WebAssembly features:** used where they pay, decided feature by feature
   (section 4): the first version uses the WebAssembly 2.0 feature set, as
   module interface version 3, which also allows tail calls and exception
   handling so adopting them later needs no new version; no GC, and so no
   typed function references; memory64 not now. The default memory maximum
   rises from 1 GiB to 4 GiB.
7. **Interface check:** until the bootstrap, the `bone` custom section is
   compared with the C back end's byte for byte, apart from `frame_bytes`;
   both back ends write version 3 (section 5). After the bootstrap, behavior
   is the reference.

## 2. Input: `BoneIr` in Bone

The front end in Bone ends with `check_lowering` (`compiler/lowering.bone`),
which makes every check the C compiler makes up to and including IR
lowering (`compiler/README.md`, stage 4, done). It returns diagnostics and
the type of each expression and local, keyed by span; it builds no IR. The C
back end compiles `BoneIr`, which holds what the checked tree does not: each
call's resolved callable and dispatch evidence, intrinsic ids, places as a
root and projections, compound assignment kept with its operator and `for` as an iteration expression of its own, obligations in
checking order, recursion cycles and `lambda_predecessors`, and which
expressions can assign to which locals (`src/ir_writes.c`). Emitting from the
tree would re-derive these while walking, which AGENTS.md rules out, and
would lose the construct-by-construct correspondence with `src/wasm_emit*.c`
that makes the port reviewable. The port is not a new IR: it anticipates
neither the mid-level IR of "After v0.1" nor a second back end's shared form.

**Shape.** Walking flat arrays by index recursively would need a measure on
every cycle, since an index is not a part of its argument. So expressions,
statements, places and patterns are trees of enums and records, each node
with its type id and span, and the emitter recurses on parts of its argument,
as `format.bone` does. Types are interned (`List<IrType>` and a `Map` from
type to id), so a type is an `Int64` usable in instance keys. Definitions,
callables, locals, fields and variants stay flat tables, as in `resolved.bone`.

**Builder** (`compiler/ir.bone`, `compiler/lower*.bone`): runs after
`check_lowering` succeeds and reports nothing; every user-facing check is in
stage 4. It takes each callable's `cycle` from `recursion.bone`'s components,
and adds there the two facts no Bone check needed: `lambda_predecessors` and
whether a lambda lies on a cycle of lambdas alone (`compiler/README.md` lists
them as not ported). `ir_writes.c` becomes a walk of the tree. Not ported:
`local_use` and its validator (the emitter computes last uses itself),
`bone_ir_callable_matches_requirement`, the validated-IR layer, the
interpreter's hooks, and guards of what the checks already guarantee, each
named in its commit message.

## 3. Output: writing the binary

**Encoder** (`compiler/wasm_encode.bone`, independent of the rest of the
compiler): LEB128, names, section framing, and one function per instruction
used (`i64_add(inout code)`, `local_get(inout code, index)`). Each function
body is its own `Bytes`, which also bounds what an interpreter run copies.

**Indices.** Function types are interned by arity (every signature is `(i64
× n) -> i64`); static data, table slots and globals are assigned on first
use; heap base and memory size are written at assembly. Imports take the
lowest function indices but are discovered while bodies are lowered, so
`call` targets are written as five-byte padded LEB128 (valid in the binary
format) and patched at assembly, which writes the table from the same map.

**Emitter** (`compiler/wasm_*.bone`): the port of `src/wasm_emit*.c`, file for
file where that helps review: instances, values, equality and hashing with
their walks on a stack in linear memory (`bone:equal_walk`, `bone:hash_walk`,
`bone:render_walk`), data routines, memory (allocator, retain, release, the
dead stack), last uses, bodies, contracts and measures with the
`bone.cycle.N.*` globals of lambdas on cycles, failures and rendering,
dispatch units, the host interface, and the entry with its refinement checks
of arguments. Where the C code reuses a Binaryen expression, the writer uses
`local.tee` and a scratch local. The description is the encoding half of
`src/program_description.c`, written as `wasm_cli.c` appends it.

**Rules.** `inout` is written in place only by calls that cannot fail, so the
emitter does not fail: it records an unsupported construct, as the parser
records errors. Output goes through a `Directory` root; the corpus is built
in batches of at most 256 arguments, as the front-end comparisons are.

## 4. WebAssembly features

The current standard is WebAssembly 3.0 (2025-09-17), which adds the rows
below from tail calls to relaxed SIMD, a deterministic profile and custom
annotations to 2.0's first six rows. Modules today use WebAssembly 1.0 with
mutable globals (`src/wasm_emit.c`).

| Feature | Wasmtime 49.0.1 | Chrome | Firefox | Safari | Node | Decision |
| --- | --- | --- | --- | --- | --- | --- |
| Bulk memory | yes | 75 | 79 | 15 | 12.5 | v1, used |
| Sign-extension | yes | 74 | 62 | 14.1 | 12.0 | v1 set |
| Multi-value | yes | 85 | 78 | 13.1 | 15.0 | v1 set |
| Non-trapping float-to-int | yes | 75 | 64 | 15 | 12.5 | v1 set |
| Reference types | yes | 96 | 79 | 15 | 17.2 | v1 set |
| SIMD128 | yes | 91 | 89 | 16.4 | 16.4 | v1 set, used later |
| Tail calls | yes, ran | 112 | 121 | 18.2 | 20.0 | allowed in version 3; used when measured |
| Exception handling (`exnref`) | yes, ran | 137 | 131 | 18.4 | 24.15 | allowed in version 3; used when measured, needs the spec |
| Typed function references | yes, ran | 119 | 120 | 18 | 22.0 | only with GC |
| GC | yes, ran | 119 | 120 | 18.2 | 22.0 | no (section 10) |
| Memory64 | yes, ran | 133 | 134 | flag only | 24.0 | later |
| Multiple memories | yes | 120 | 125 | no | 22.0 | no use |
| Relaxed SIMD | yes | 114 | 145 | flag only | 21.0 | no |
| Extended constant expressions | yes | 114 | 112 | 17.4 | 21.0 | when useful |
| Branch hinting (not 3.0) | flag | 137 | flag | 16 | flag | with an optimizer |
| Wide arithmetic (not 3.0) | yes | flag | flag | flag | flag | no |

**Verified:** the Wasmtime column, by validating a module that uses each
feature against the Wasmtime 49.0.1 C API library in `.deps`, with the
default `wasm_config_t` that `src/wasm_host.c` starts from; "ran" means it
also instantiated and returned the right result with fuel on (macOS x86-64).
Custom page sizes were rejected by default; the C API build has only the DRC
and null collectors (`wasmtime/conf.h`). **Not verified:** the browser and
Node versions, taken from the webassembly.org feature table (`features.json`,
read 2026-12-16) without running those engines; the claims below on
collection timing and memory64 bounds checks, from engine documentation.

**v1: version 3, the WebAssembly 2.0 feature set plus tail calls and exception
handling.** A module may use any WebAssembly 2.0 feature, `return_call` and
the `exnref` instructions; the minimum engines are therefore those of exception
handling (Chrome 137, Firefox 131, Safari 18.4, Node 24.15). Allowing them
does not mean using them: each is adopted when measured to pay, and exception
handling also needs the specification change below. The Bone back end uses bulk memory from the start:
`memory.copy` replaces `bone:copy_bytes` and the copy loops of lists,
one-level copies and appends; `memory.fill` empties the free-list heads at
entry. The version changes because the interface states the feature set a
host engine needs; nothing else in it changes, and every engine above runs
it. SIMD128 is in the set so that text search, UTF-8 validation and hashing
for the real tools (ROADMAP step 4) need no new version.

**Tail calls: later.** The language has no tail-call guarantee, and the
call-depth counter counts every call, as the interpreter does; a body's
epilogue (`ensures`, releases, leaving the depth) runs after its last call,
so few Bone calls are tail calls. The table entry of a plain function value
(depth check, then the body, which leaves the depth) could `return_call`
the body and shrink `frame_bytes`. A small gain, after the bootstrap; proper
tail calls in the language would be a specification decision.

**Exception handling: later, and it needs a specification change** (which
says no Wasm exception handling is used). `fail` would `throw` one tag with
the error type, value and span, and `try ... recover` become a `try_table`:
the test of `bone.pending` after each fallible call goes away, and a failed
call writes nothing back to `inout` places by construction. But most
functions release references, leave the depth, restore measure globals or
check `fails` lines on the way out, so they keep a handler (`catch_all_ref`,
clean up, `throw_ref`) where today they have a failure exit, and throwing may
cost more than branching in loops that recover often (`memory_recover_churn`).
Measured after the bootstrap. Runtime errors stay traps with the failure
globals and the tag is not exported, so only the feature set would change.

**GC: not adopted.** Four decisions stand against it. (1) In-place update is
"a reference count of one" in both back ends (specification, Representation
and in-place update); GC references carry no count, so appending to a value
held once would need a static uniqueness analysis and, where it fails, a
copy, turning linear loops quadratic. (2) Every value is one 64-bit slot
(ROADMAP, Decisions taken); `Int64` does not fit `i31ref`, so values would be
boxed or slots typed per instance. (3) The host places arguments and outcome
objects in linear memory with `bone_alloc`; JavaScript cannot build GC
structs, so the module would export constructors and readers and
`host/bone.mjs` would be rewritten. (4) The memory limit becomes the engine's
GC heap limit: running out is a trap without a failure code, not
`VALUE_LIMIT`, and when it happens depends on collection timing. GC would
delete the allocator, counts, dead stack and free lists, and records, tuples
and enums map onto immutable structs; decided against (section 10).

**Typed function references: only with GC.** A function value lives in
linear memory as `[table index][receiver]`, where no `funcref` fits, so
`call_ref` would gain nothing over `call_indirect`.

**Memory64: later.** The default maximum the emitter writes rises from 1 GiB
(16,384 pages) to wasm32's 4 GiB (65,536 pages), in both back ends with the
move to version 3. Memory64 would
drop the `i32.wrap_i64` before each access, but Safari has it only behind a
flag, the web caps it at 16 GiB, and engines cannot elide its bounds checks
with guard pages. It waits for a program that needs more than 4 GiB.

**No:** relaxed SIMD, whose results may differ between engines, against
Bone's determinism; wide arithmetic, flagged in every browser; multiple
memories, which nothing needs. The deterministic profile matters when
`Float64` arrives (NaN bits); branch hinting belongs to an optimizer.

**Host changes for version 3:** `src/program_description.c` reads versions 1
to 3 and `host/bone.mjs` adds 3 to `VERSIONS`; nothing else.
`docs/wasm-backend.md` (Module interface) states the feature set and engine
minimums; the specification's WebAssembly section, which records the
version, changes with the owner's agreement.

## 5. Compatibility and the interface check

The module keeps everything else a host may rely on: exports, imports (only
those reachable), failure globals and codes, the entry convention with
`bone:argument`, representations, outcome objects, the heap reset per entry
call, the call-depth counter and `bone_call_depth_limit`, and the description.

**The move to version 3** comes first, before the Bone back end emits
anything: the C back end enables Binaryen's bulk-memory feature and writes 3
(its code need not use bulk memory), and both hosts accept it, in one change.
So the two back ends never describe a module differently and the check stays
exact.

Per corpus case, `tests/programs/run.py --builder=compiler.wasm` builds the
program with the Bone compiler once and reuses the module:

1. **Behavior:** stdout, stderr, exit status and written files against the
   case's expectations. Step-limit runs stay `interpreter_only`.
2. **Description, until the bootstrap:** the `bone` section equals the C
   back end's byte for byte apart from `frame_bytes`. It is a deterministic
   function of the program and must not drift.
3. **Interface:** the same import and export names and signatures.

Code is not compared. Cases the Bone back end cannot compile yet go in
`tests/programs/bone-backend-unsupported.txt`, which works like
`wasm-unsupported.txt` and is empty before the bootstrap. `programs_js_host`
also runs on Bone-built modules. After the bootstrap behavior is the
reference: the description comparison ends, and later versions (tail calls,
exception handling) are the Bone back end's alone.

## 6. Without Binaryen

| Binaryen today | Bone back end v1 |
| --- | --- |
| Expression trees serialized as stack code | Stack code written in evaluation order |
| Names resolved, types deduped, locals grouped | Types by arity, patched call indices, one `n × i64` local entry |
| Validates the module | No validator: Wasmtime validates every module it loads, so every corpus run validates |
| `-O` (`-O3`, inlining up to 40 expressions) | None; `-O` refused until there is an optimizer |
| `frame_bytes` from locals after inlining | The emitter's own count, same formula (`128 + 16 × slots` per frame) |

Stack depth was never Binaryen's: the emitter bounds the frame and the host
sizes its thread from it. Optimization is the loss: `-O` makes
checked-arithmetic loops 3.5× and recursive Fibonacci 1.8× faster, and the
front end 1.5 to 3×, and Cranelift does not inline across functions. v1
accepts this, measures it (the compiler built by C with `-O` against the
compiler built by itself) and records it; the cheapest remedy is in the
emitter: checked arithmetic and the common `bone:list_slot` path inline.

## 7. Seed, bootstrap and CI

**First bootstrap**, with the C back end: the C compiler builds `compiler/`
(stage 1, `bone build -O`, the existing `compiler_module` fixture); stage 1
builds stage 2, stage 2 builds stage 3, and stage 2 must equal stage 3 byte
for byte. Bone gives the determinism this needs: no clock, no randomness,
maps in insertion order, directory entries ordered by name. Stage 2 becomes
the first seed: `seed/compiler.wasm`, with `seed/source.sha256`, the digest
of the sources it was built from (`compiler/` and `src/prelude.bone`, files
sorted by path; of `compiler/` the files the compiler reads, its `.bone`
files and `bone.package`, so that editing its README leaves the digest, and
not the package `compiler/embedded/`, which the seed is not built from;
`scripts/source-digest.sh`).

**Every build** (CMake, Wasmtime only): a `bone` without a compiler module
(`bone_bootstrap`) runs the seed on `compiler/` to build **A**; A builds
**E** from `compiler/embedded/`, which `bone` embeds (section 8). E is the same
compiler with an entry point that takes a capability only the host of `bone`
serves, so A builds it in a mode no command uses, `--build-embedded`
([compiler-host.md](compiler-host.md), 2026-12-21; until then `bone` embedded
B). E's behavior comes from the current sources and
its code from the current back end, so a back-end change ships without a
seed update. When tests are built, A also builds **B** from `compiler/`, an
ordinary program, which the comparison tests run with `bone run`.

**Checks:** the **fixed point**, `bone build compiler` (E at work) writes C
and B = C; and **the seed
reproduces itself**, A = seed whenever `seed/source.sha256` matches the
current sources. There is no diverse double compiling: the C back end is
deleted with the first seed (section 10, item 6), so no second path exists
to converge with.

**Updating the seed** (`scripts/update-seed.sh`): build A, B and C with the
current seed, require B = C, copy B to the seed and write the digest, in a
commit of its own holding only those two files and stating the seed's size,
so anyone can reproduce it. Only when needed: when `compiler/` or the
prelude needs a language feature or prelude function the seed rejects, or
when the seed miscompiles the current sources. A new feature lands in two
steps: implement it unused, update the seed, then use it in `compiler/`.

**History size.** The seed holds only code and the `bone` section. Today's
front-end module (`-O`) is 1.18 MB, 330 KB under gzip -9, about what git
stores per version since binaries delta poorly; the whole compiler will be
larger (measured at stage 6). Plain git, no LFS; updating only when needed
keeps this to a few updates per release.

**CI.** A **Linux Wasm job** now needs only Wasmtime's Linux C API archive,
which removes the ROADMAP blocker (Binaryen's Linux release). The CMake
option needs only the Wasmtime host, which runs the seed and built modules;
the Binaryen emitter is deleted with the C back end. The Linux job builds A,
B and C, checks the fixed point and the seed, and runs the corpus and
front-end comparisons with B, each case built once and its runs in parallel
(`tests/bone_runs.py`). The macOS Wasm job runs the same checks. The fixed
point is in the fast
suite if A, B and C build in under about 30 seconds, otherwise `slow`, which
both Wasm jobs run. When B ≠ C, diffing a corpus case built with A and with B
points at the miscompiled function.

## 8. After the bootstrap: `bone build` and `bone test`

**`bone build`.** The C `bone` embeds B and runs it on the C host, granting
the package as a read-only root, the output directory, and the prelude as an
in-memory read-only root (the C host gains in-memory roots, as
`host/bone.mjs` has). Wasmtime compiles today's 1.18 MB front-end module in
0.33 s (measured, 16 cores), so the build also embeds Wasmtime's serialized
compilation of B (`wasmtime_module_serialize`; deserializing took 1 ms) and
compiles B only when the engine refuses that. `bone run --wasm` and `bone
test --wasm` build in memory the same way. As built at stage 6: the C front end
checks the program and reports its diagnostics first; the root granted as
the package is the working directory, or as far up as the path leads with
`..`, or `/` for an absolute path, and `--prefix` makes the module name the
files as the path does; the output directory is in memory too.

**`bone test`.** The module of tests (one export per test, as today) explains
its own false tests. Each test's top-level conjuncts are evaluated into
locals, as are the operands of a conjunct that is a comparison. When the
result is false, the module renders the first false conjunct's span and, for
a comparison, its operator and both operands, with the `bone:render:<type>`
helpers of unhandled failures, and leaves that `Text` in an exported global
`bone_test_explanation` (0 when the test passed), which the host prints as
`bone test` does now. Before the bootstrap the corpus's test-command cases
check that the rendering matches the interpreter's. `bone build` never
writes a module of tests, so this is not part of the stable interface.

## 9. Stages of work

Each is checked on the corpus against the C back end; `compiler/README.md`
records how many cases agree and the build time.

1. **IR and version 3.** The C back end and hosts move to version 3; the
   description encoded from the Bone IR equals the C module's for each case.
2. **No aggregates yet:** the encoder, `Int64`, `Bool` and `()`, control
   flow, calls, contracts, refinements, measures, call depth, and entry
   arguments of those types.
3. **Memory and data:** allocator, counts, last uses, aggregates, text,
   bytes, lists, maps, in-place update, equality and hashing; the memory
   stress cases (`memory_*`, `tests/stress/memory/`) stay within the limit.
4. **Failure, capabilities, function values** and the test explanation; the
   unsupported list empties, `examples/` and `programs_js_host` pass.
5. **Speed:** stage 1 against B on the compiler and `tests/stress/memory/`,
   measured before the C back end is deleted.
6. **Bootstrap:** stages 1 to 3, the seed and its checks, the Linux Wasm job,
   `bone build` on the embedded module, the front-end comparisons on B; the
   C back end and Binaryen are deleted in the commit right after the one
   that adds the seed, which holds only the two seed files (section 7).
   Done: see "Stage 6" in `compiler/README.md`.
7. **The C front end and the interpreter** are deleted; `check`, `fmt` and
   `inspect` run on the embedded compiler (section 10, item 6).

## 10. Decided on 2026-12-16 (formerly open)

Each decided by the owner on 2026-12-16:

1. **Optimizer:** when the language is feature complete. Then either the back
   end emits an IR an optimizer can work on, which serves every later target
   for free, or it hands its output to Binaryen. Until then the Bone compiler
   refuses `-O`, and the specification's sentence that `-O` runs Binaryen's
   optimizer describes only the C back end. Since the bootstrap that
   sentence is gone and `-O` is a usage error (exit status 2) of `bone
   build`, `bone run` and `bone test`.
2. **Wasm GC: no.** Reference counting, in-place update by count, one 64-bit
   slot per value and host-placed values stand.
3. **Memory limit:** the default maximum rises to 4 GiB.
4. **Exception handling and tail calls:** version 3 allows both, with the
   higher engine minimums; each is used only when measured to pay.
5. **Other commands:** everything is rewritten in Bone eventually, `check`,
   `fmt`, `inspect`, the interpreter and the command line included. The C
   code that remains is the host that embeds the compiler.
6. **The C compiler goes, decided on 2026-12-19.** A C copy that is not
   kept up only goes stale, so it is deleted rather than kept as a
   benchmark. The C back end is frozen now: no new features, fixes only
   where it is wrong as the reference for stage 4. It is deleted in the
   commit right after the one that adds the first seed, with Binaryen; this gives up diverse
   double compiling, and `-O` until the optimizer. The C front end and the
   interpreter follow right after the bootstrap, with `check`, `fmt` and
   `inspect` running on the embedded compiler; what only the interpreter
   tests (step limits) moves to Wasm or is dropped. Until then, new
   features go into both front ends.
