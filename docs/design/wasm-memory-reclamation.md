# Design: memory reclamation in the WebAssembly back end

Status: draft for the owner's decision. No compiler code depends on it yet.
Spec "Later" row: *Memory reclamation: freeing memory within one entry call in
WebAssembly.*

## 1. Summary

Today a module bump-allocates, frees nothing during an entry call, and resets
the heap when the next call starts (`docs/wasm-backend.md`, Memory). This
design gives every heap object a reference count, frees an object when its
last reference is dropped, and reuses freed blocks before memory grows. Because
Bone values cannot form cycles, counting is complete: no tracing collector is
needed. In a second step the counts replace owner tokens and text spare-room
locals as the test for in-place update, so the Wasm back end decides "may I
write this in place?" exactly as the interpreter does (count is one).

What self-hosting and real tools need from it:

- **Bounded memory for long runs.** A self-hosted compiler runs a whole
  compilation in one entry call. It builds and discards tokens, trees, types
  and texts in every pass; with a bump allocator the high-water mark is the sum
  of everything ever built and exhausts the 1 GiB limit on modest inputs.
- **O(1) in-place update everywhere the interpreter has it.** `+=` on a text
  held in a record field, and state threaded through calls (`state =
  step(state)`), must not copy the whole value each time. Tokens cannot express
  that a value passed in and returned is still unique; counts can.
- **Deep values.** Freeing must handle a value hundreds of thousands of levels
  deep without using the Wasm stack.

## 2. Proposed specification text

Nothing in the language changes: no syntax, typing, effects, contracts or
diagnostics. There are no new diagnostic codes. Running out of memory stays
`BONE-RUNTIME-VALUE-LIMIT` with the message `Wasm memory limit exceeded`. What
changes is the Execution chapter's description of WebAssembly, one cost
guarantee, the data-layer limits, the "Later" table and the changes list. The
text below replaces or adds to `docs/specification.typ`.

**@wasm, replace the *Values* and *Memory* bullets:**

```typst
- *Values.* Every Bone value is one Wasm `i64`: integers and Booleans directly, everything else as a pointer to a heap object (text, records, tuples, enums, function values, lists, maps). Every heap object carries a count of the references to it, kept in a header before the address the value holds, so the layout of the object itself is the one `docs/wasm-backend.md` gives. Copying a value that something may keep adds a reference; dropping a variable, a field or a temporary removes one.
- *Memory.* One exported linear memory. An object whose last reference is removed is freed, and what it refers to loses a reference in turn; freed memory is reused before memory grows. Freeing a value of any depth takes no Wasm stack. The heap is reset at the start of each entry call. Exhausting memory is a runtime error, `BONE-RUNTIME-VALUE-LIMIT` with the message `Wasm memory limit exceeded`.
```

**@runtime-representation, replace the second paragraph (owner tokens) with:**

```typst
WebAssembly uses the same rule as the interpreter. A write through a place first makes every object on the path held by that place alone, copying it (one level) when its reference count is above one, and then writes in place; `xs += more` appends in place when the place alone holds the storage and it has room, doubling the room as needed; `p += e` on a text extends its bytes in place under the same condition as in the interpreter. The layout of lists and maps is in `docs/wasm-backend.md`.

A value never refers to itself, directly or through other values. A value is built only from values that already exist, and a write in place stores only into an object that nothing but the written place holds: the value being stored was computed before the write, so if it held that object the object's count would be above one and the write would go to a copy. Counting references therefore frees every value the program can no longer reach.
```

**@collection-values, append to the second paragraph:**

```typst
In WebAssembly the memory of a value that no variable, parameter, `old(...)` snapshot, value under construction or pending result can reach any more is reused before memory grows, so a loop whose live values stay bounded runs in bounded memory. Whether a program exhausts memory (`BONE-RUNTIME-VALUE-LIMIT`) depends on how much data it holds at once, not on how much it has built. Freeing takes time in proportion to the objects freed, and that time is charged as engine fuel like any other work; the interpreter's step and value budgets are unchanged, since they meter work, not live data.
```

**@data-gaps, replace the third bullet with:**

```typst
- A list or map passed as an `inout` argument is copied once in each call that writes it, in both back ends (above). Memory freed during an entry call is reused but never returned to the host: a WebAssembly memory does not shrink, so the module keeps the size its largest moment needed until the instance is discarded.
```

**@wasm, *Differences* bullet, append:** `The interpreter's value and text budgets count what a run builds; the WebAssembly memory limit bounds what it holds at once.`

**@later:** delete the *Memory reclamation* row.

**@changes, under Changed:** `- The WebAssembly back end frees memory during an entry call by counting references, and decides in-place update by the same rule as the interpreter (@wasm, @runtime-representation).`

**`docs/wasm-backend.md`** gets the implementation detail: the header, size
classes, the shape table, release without recursion, the parameter
convention, and the removal of owner tokens and text growth limits (section
4). The module interface stays version 1 (decision 4).

### Identical behavior in both back ends

Reclamation is unobservable: output, failures and exit status are unchanged
for every program that ran before, and a program that failed only with
`Wasm memory limit exceeded` because of garbage now runs to completion, as it
did in the interpreter. Step charging does not change in the interpreter.
In Wasm, retaining, releasing and freeing consume fuel, so a run under
`--max-steps` stops at a different point than before; it already stops at a
different point than the interpreter.

## 3. Decisions for the owner

1. **Reclamation strategy.** Recommend reference counting in generated code,
   with deferred, non-recursive release. Alternatives: (a) a region per call
   frame with returned values deep-copied out: O(size) on every return,
   quadratic for state threaded through calls; (b) a tracing collector: the
   roots live in Wasm locals the module cannot scan, so every pointer would be
   spilled to a shadow stack at every call and allocation, which defeats
   Binaryen's local optimization, and it buys nothing, since values have no
   cycles; (c) WasmGC: changes the value representation from `i64` to
   references, breaks module interface v1 and the host's value building, and
   loses in-place update.
2. **Replace owner tokens and text spare-room locals with count-is-one.**
   Recommend yes, as the second milestone. It deletes the token and marker
   machinery, makes `+=` on a text in a field O(1) as in the interpreter, and
   leaves one rule for both back ends. Alternative: keep tokens for in-place
   decisions and use counts only for freeing. That is two invariants to keep
   true together, and it keeps the quadratic cases.
3. **Make bounded memory a guarantee in the specification.** Recommend yes,
   worded as the cost guarantee in @collection-values ("a loop whose live
   values stay bounded runs in bounded memory"), tested by corpus cases that
   would exhaust 1 GiB without reclamation. Alternative: describe it only in
   `docs/wasm-backend.md`, as an implementation property.
4. **Module interface.** Recommend keeping version 1 unchanged. The count
   header sits before the object's address, so every layout a host reads or
   builds is unchanged. `bone_alloc` returns objects that are never freed
   (bounded by what the host builds: arguments and `Configuration.read`
   results), and the owner word of lists and maps stays in the layout,
   written 0 and ignored. Alternative: interface version 2, which drops the
   owner word and exports `bone_retain`/`bone_release` so hosts can hand
   values in and out without leaking. Wait for a host that keeps an instance
   across many calls with large arguments.
5. **A memory-limit option.** Recommend no new option now: the corpus cases
   churn more than the fixed 1 GiB limit (about 2 GiB of garbage in under a
   second in Wasm). Alternative: `bone run --wasm --max-memory=N` and the
   matching corpus field, which makes the tests cheaper and lets tools cap
   memory, at the cost of one more CLI flag and a limit only one back end has.
   **Done on 2026-12-16**, once the default maximum rose to 4 GiB and the
   churn cases grew past it: `bone run` and `bone test` take
   `--max-memory=N` (MiB) in both back ends, the interpreter applying it to
   what its value and text budgets count, and the churn cases run their Wasm
   modes with 256 MiB (`wasm_max_memory`). See the specification (The
   reference interpreter) and `docs/wasm-backend.md` (Memory, Failures).

## 4. Implementation sketch

### Object header and allocator (`src/wasm_emit_runtime.c`, `src/wasm_emit.c`)

Every heap object is preceded by one 8-byte header at `address - 8`:
`[count: u32][class: u8][shape: u24]`. A count of `0xFFFFFFFF` is *sticky*:
the object is never counted or freed. The count cannot overflow otherwise. A
32-bit memory holds fewer than 2^29 eight-byte slots, so fewer references than
that can exist.

- **Static data** (text literals, failure messages, the shared payload-less
  enum values, plain function values) is emitted with a sticky header, so the
  retain and release routines need no address test.
- **`bone:alloc(size, shape)`** rounds `size + 8` up to a size class: 16 bytes
  and up in quarter-power-of-two steps, under 256 classes. It pops the class's
  free list, whose heads are in a static table and whose links go through the
  freed blocks' first word. When the list is empty it bumps the existing heap
  pointer, growing memory as today. Waste is at most 25% per object, plus
  per-class fragmentation. There is no coalescing; the corpus and benchmarks
  will show whether it is needed.
- **Exported `bone_alloc(size)`** keeps its signature and returns a sticky
  object (decision 4).
- **Entry reset** also clears the free-list heads.
- **`bone:retain(p)`**: if `p`'s count is not sticky, add one.
  **`bone:release(p)`**: if not sticky, subtract one; at zero, push `p` on
  the *pending* stack, threaded through the dead object's count field (a
  32-bit address). If no drain is running, drain: pop, release each pointer
  slot of the popped object as its shape says, which may push more, then
  return its block to its class list. No recursion, no extra memory, any
  depth.
- **Shapes** are a static table that `bone:release` interprets. A shape
  only says which slots hold pointers: *leaf* (text, and lists or maps of
  `Int64`/`Bool`), *slots* (a bitmask over record or tuple slots), *list*
  (every element), *map* (keys and/or values), *enum* (one bitmask per tag),
  and *function value* (slot 1 if non-zero). The child's own header says how
  to free the child, so shapes deduplicate across types, and a module has a
  few dozen. No `call_indirect`.
- **Unhandled failure rendering** today grows its text by allocating past the
  last allocation. It switches to bumping the top of the heap directly, which
  stays correct because the entry call ends right after.

### Reference discipline in generated code (`src/wasm_emit_body.c`, `src/wasm_emit_data.c`)

The existing "giving a value away" and "lending" analysis already marks every
read that lets something keep a value. That is where a retain goes.

- **Every expression yields an owned (+1) or a borrowed (+0) result.**
  Literals, constructors, `+`, calls and runtime routines are owned. A lent
  place read is borrowed. A place read that gives the value away is a retain,
  or a move on a last use (below). A consumer that does not keep an owned
  result (an operand of `==`, an expression statement, an argument to a
  borrowed parameter) releases it afterwards.
- **Locals.** Every Wasm local that holds a heap value owns one reference and
  starts at 0 (release ignores 0). A `let` or pattern binding releases the
  local's previous contents before storing; inside a loop, that frees the
  previous iteration's value. Assignment releases the old value after the new
  one is computed. The function epilogue, on both the normal and the failure
  exit, releases every heap local, `old(...)` snapshot slot and `inout` cell
  block. The hard part is the emitter's slot reuse (`bone_wasm_slot_set`): a
  reused slot must be released when it is rebound, and every IR local mapped
  to it must start from a released slot.
- **Temporaries across a failing call.** In `f(a + b, try g())`, `a + b` is
  owned and still on the Wasm stack when `g` fails. Owned operands evaluated
  before a call that can fail are stored in function-level temporary slots,
  which the failure exit releases. Without this, a loop that recovers
  failures would leak once per iteration. Runtime errors trap and need no
  cleanup: the entry call is abandoned and the heap reset.
- **Parameters are borrowed unless the function keeps them.** Per function
  instance, a parameter is *owned* when some read of it gives it away (stored,
  returned, bound to a `var`, passed to an owned parameter). Otherwise it is
  *borrowed*: callers pass it with no retain, and read-only access to large
  state costs no counting. This is the Lean 4 convention and reuses the
  give-away analysis.
- **Last-use moves.** A backward liveness pass over each function's IR
  statements (loops to a fixed point) marks a give-away read of a local that
  no later read can see. That read moves the reference instead of retaining it
  and zeroes the local. `state = step(state)` then passes a count-one value,
  and the callee's writes are in place: O(1) instead of O(size) per call.
  This is the one piece of new analysis. It lives in the emitter, not the
  shared IR, until the interpreter wants it too.
- **`inout`.** The caller retains into the cell as today, so the callee
  copies once per call. This is unchanged and stays documented in @data-gaps.
  (Moving into the cell would leave the caller's place unreadable if the call
  fails and is recovered.)
- **In-place update by count (milestone 2).** `bone:list_own`, `bone:map_own`,
  `bone:list_append`, the map insert helper and `bone:text_append` test
  `count == 1` instead of the owner token. Records and tuples on a written path
  are written in place when their count is one, as `bone_interpreter_value_own`
  does, instead of being rebuilt. The capacity of a text is its block's class
  size, read from the header. This deletes `bone.owner`, `bone.text.spare`,
  every hidden token and limit local, and the marker dance in `+=`.

### Binaryen

Retain and release are small module functions. `-O` inlines retain and the
fast path of release. Binaryen cannot cancel a retain/release pair, because
both touch memory, so the emitter must not produce pairs: borrowed
parameters, lent reads and last-use moves are where the savings come from.
Without `-O` each is a call. The emitter's `frame_bytes` stack bound grows only
by the temporary slots. Release uses no stack.

### Host (`host/bone.mjs`, `src/wasm_cli.c`, `src/wasm_host.c`)

No change under decision 4. Hosts build arguments with `bone_alloc` (sticky)
and read the result after the call. The entry wrapper does not release the
result; the next call's reset reclaims it.

### Size and commit order

Estimated +1,900 lines and -450 lines (net about +1,450) in
`src/wasm_emit_*.c`, plus documentation.

1. **Header and allocator, nothing freed yet** (~350 lines). Sticky static
   headers, `bone:alloc` with size classes and shape argument, shape table.
   Behavior unchanged; the whole corpus passes in `--wasm` and `--wasm -O`.
2. **Retain/release and freeing of locals and temporaries** (~800 lines).
   Owned/borrowed results, bindings, assignment, epilogues, failure-exit
   temporaries, deferred release. Adds the churn and deep-release corpus
   cases (section 5). Updates the spec's Memory bullet, the @collection-values
   guarantee, the Later table and `docs/wasm-backend.md`.
3. **Borrowed parameters** (~200 lines). Pure performance; the benchmarks
   gate it.
4. **In-place by count; delete tokens and text limits** (+300 / -450 lines).
   Replaces the second paragraph of @runtime-representation and the
   @data-gaps text-in-field bullet. Adds the field-text and state-threading
   cases.
5. **Last-use moves** (~300 lines). Adds the state-threading benchmark and its
   corpus case at a size that times out without it.

Each commit runs the fast suite in both the default and the Wasm build.

## 5. Tests and benchmarks

All behavior tests are corpus programs (`tests/programs/<name>/main.bone` plus
`case.json`), run through the interpreter, `--wasm` and `--wasm -O`. Each one
asserts only output and exit status. A case "fails without reclamation" because
the Wasm run hits `Wasm memory limit exceeded` or the 120 s timeout. None pins
counts, sizes or allocation numbers.

| Case | What it does | Proves |
| --- | --- | --- |
| `memory_text_churn` | doubles a text to 64 KiB, then 16,384 times `let t = chunk + to_text(i)` and sums lengths | temporaries freed (2 GiB of garbage, about 130 KiB live) |
| `memory_list_churn` | 20,000 times builds `base + base` of a 4,096-element list inside a function, returns its checksum | owned call results and locals freed at exit |
| `memory_map_remove_churn` | repeatedly `remove` and re-insert in a 1,000-entry map | `remove` results freed; old map released on assignment |
| `memory_recover_churn` | a loop calls a function that builds 128 KiB, then `fail`s, and recovers each time; also fails mid-argument (`f(a + b, try g())`) | failure exits release locals and temporaries |
| `memory_deep_release` | builds a 200,000-deep `Chain` and drops it, 50 times; also a `List<Node>` tree | release takes no stack; no internal error |
| `memory_shared_survives` | keeps `let before = xs`, an `old(...)` snapshot, a `for` source and a record field holding the same list while the original is rewritten and dropped | counts keep shared values alive; value semantics |
| `memory_loop_rebinding` | `let` and `match` bindings in a 100,000-iteration loop that build lists, with `break` and `continue` | rebinding releases the previous iteration's value |
| `text_append_in_field` | 400,000 `record.body += "x"` and `xs[i].name += "y"` | O(1) append through fields (milestone 2) |
| `state_threading` | `state = step(state)` 100,000 times, `step` appends to a list inside a record | last-use move, O(n) total (milestone 5) |

The existing `list_value_semantics_*`, `map_value_semantics_*`,
`text_append_value_semantics`, `list_large_build_and_update`,
`map_large_build_and_update`, `text_large_build` and `memory_growth` cases must
keep passing unchanged. They are the check that in-place update by count
never becomes observable.

C unit tests: there are no new diagnostics. `tests/` gets one Wasm-labeled
test that runs a module built by `bone build` twice in one instance through
`src/wasm_host.c`, the second time after a first call that failed with the
memory limit, and checks that both produce the right output, since the reset
must also clear the free lists. `tests/programs/js_host.py`, which runs corpus
cases through `host/bone.mjs`, runs the churn cases too, to confirm that
interface v1 is unchanged.

**Benchmark plan.** These programs live outside the corpus, in
`tests/stress/memory/`, and are run by hand at every milestone. Results are
recorded in the "Measured" table of `docs/wasm-backend.md`, as the in-place
work did. For each program, time is the median of 5 runs and peak resident
memory comes from `/usr/bin/time -l` on macOS (`-v` on Linux). Each is run
with `bone run`, `bone run --wasm` and `bone run --wasm -O`, before commit 1
and after commits 2, 4 and 5.

| Program | Expected effect |
| --- | --- |
| build 200,000-element `List<Int64>` with `+=`, rewrite twice (existing) | time within +15%; memory unchanged (live-dominated) |
| 4,000 `Int64` + 1,000 `Text` map keys (existing) | time within +15% |
| 400,000 text `+=` building 2.2 MB (existing) | unchanged |
| text churn, 16,384 × 128 KiB | before: memory limit; after: tens of MB |
| `record.body += piece`, 400,000 times | before: quadratic bytes; after milestone 4: linear, like the interpreter |
| `state = step(state)`, list of 100,000 in a record | before milestone 5: quadratic time; after: linear |
| 200,000-deep chain built and dropped 50 times | release time linear in nodes |

Expected overall: allocation-heavy code runs 0–25% slower without `-O`, with
`-O` within about 10%, because counting is mostly on give-away reads, which
already cost a fresh token today. Programs that produce garbage get a high
water mark proportional to their live data, within the size-class waste,
instead of to everything they built. Once text slicing exists, the self-hosted
lexer and parser running over the corpus become the headline benchmark.

## 6. What this does not do

- No language change: no `Drop`, no regions, no allocator capability, no
  user-visible memory (see "Not part of Bone").
- It does not return memory to the host or shrink the Wasm memory.
- It does not free host-built values (`bone_alloc`: arguments and
  `Configuration.read` results) before the entry call ends (decision 4).
- It does not make `inout` lists and maps O(1) per call; they are still copied
  once per call that writes them.
- It does not change the interpreter, its budgets or its step charging. Its
  value and text budgets stay cumulative work meters.
- It does not make equality or failure rendering non-recursive; their depth
  bound is unchanged.
- It adds no hashing to maps and no compaction or coalescing of free blocks.
- It does not use WasmGC, Wasm exception handling or threads.
