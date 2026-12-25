# Wasm backend

This is the design of the Bone → WebAssembly backend behind `bone build`,
`bone run` and `bone test`: `compiler/wasm_emit*.bone`.

## Principle

The backend compiles the typed IR (`compiler/ir.bone`) construct
by construct, and `bone run` and `bone test` run every program as the module
it builds. The specification defines the semantics; the program corpus in
`tests/programs/` checks the stdout, stderr and exit status of every case
against its expected outputs (`tests/programs/run.py` describes the case
format).

There is no intermediate IR between the typed IR and the module. Bone's control flow is
structured (`if`, `match`, `while`, `loop`, `break`, `continue`, `return`,
`fail`, `try`), so it maps directly onto Wasm blocks and loops.

```text
source → check → typed IR ──► compiler/wasm_emit*.bone → module bytes
                                   (bone build, bone run, bone test)
```

## Instances

Generic callables are monomorphized. The unit of emission is an *instance*: a
callable plus a concrete type-argument list. Emission starts from the entry
point and follows calls with a worklist; each instance is emitted once. Trait
method calls are resolved statically from the dispatch evidence recorded in the
IR once type arguments are concrete: a call site's evidence either names the
implementation method or forwards one of the caller's own bounds, which the
caller's instance already has resolved, so an instance is identified by its
callable, its type arguments and the methods its bounds resolve to. Unreachable
callables are not emitted.

## Values

Every Bone value is one Wasm `i64`.

| Bone type | Representation |
| --- | --- |
| `Int64` | the integer |
| `Bool` | `0` or `1` |
| `()` | `0` |
| `Text` | pointer to `[length: i64][bytes…]` (UTF-8, not validated) |
| `Bytes` | as `Text`: pointer to `[length: i64][bytes…]` |
| `List<T>` | pointer to `[reserved: i64][length: i64][capacity: i64][elements…]`, one 8-byte slot per element |
| `Map<K, V>` | pointer to `[index: i64][count: i64][capacity: i64][key, value, key, value…]`, entries in insertion order; `index` is 0 or the map's hash index (below) |
| record, tuple | pointer to one 8-byte slot per field, in declaration order |
| enum (`Option` is an ordinary one) | pointer to `[tag: i64][payload slots…]`; the tag is the variant's ordinal in its declaration (`none`=0, `some`=1) |
| distinct, refined | the representation of the underlying type |
| capability | pointer to `[definition][payload][field...]`: the definition is the capability the value was built as; the payload is the host's opaque handle for a capability the host supplied (entry capability parameters are numbered from 1 in parameter order), the source capability of a wrapper, or `0` for a capability built from nothing but its data; then one word per data field, in declaration order, as a record holds its fields. The host never sees a field: the prelude's capabilities have none. Freeing a capability releases its source and its counted fields |
| function value | pointer to `[function-table index][bound receiver, or 0]`; a plain function's value is one shared static object; a lambda's receiver is its environment (below) |

Records, tuples and enum values are immutable once constructed, so copies,
moves and shared borrows all pass the same `i64`. A record update
(`base with { … }`) allocates a new record whose unnamed slots hold what the
base's slots hold; on a refined value the type's predicate is then checked as
at its construction. Every heap object has a reference count (see Memory),
and an object is written in place only when its count is one, that is, when
the place being written is the only holder (see In-place update); to every
other holder all values behave as immutable. A value without a payload (`none`, a
field-less enum variant) is one shared static object per tag. Mutation is
expressed on locals:

- `var` locals are Wasm locals.
- Assigning through a place (`p.x = v`, `t.0 += 1`, `xs[i] = v`,
  `m[k].count += 1`) walks the path from the local: each object on it is
  written in place when the path holds it alone, and otherwise replaced by a
  copy of one level first.
- An `inout` argument is passed as a pointer to an 8-byte cell. The caller
  stores the current value of the argument place in the cell, calls, then
  assigns the cell's value back to the place. If the call fails, nothing is
  written back because the whole entry call is abandoned. The callee works on
  a local copy and stores it to the cell in its epilogue. A function allocates
  the cells for all its call sites once per activation, so a loop around an
  `inout` call does not grow the heap. When the call cannot fail and the
  argument is a whole local, the local gives its reference up once every
  operand is evaluated, so the cell holds the only one and the callee writes
  in place; the write-back stores it in the local again. A call that can fail
  keeps the local's reference, so a failure leaves the local as it was.

Equality is structural and type-directed: the backend emits one comparison
helper per concrete type on demand. Two lists are equal when they have the
same length and equal elements in order; two maps are equal when they have
the same number of entries and every key of the left one is in the right one
with an equal value, whatever the order. Two pointers that are the same
object are equal without looking further.

The helpers of a recursive type, one whose values can hold values of the same
type (a chain whose links hold the rest of the chain, a node with a list of
nodes), do not call each other once per level of nesting: equality, hashing
and failure rendering on such a type are walks. A walk (`bone:equal_walk`,
`bone:hash_walk`, `bone:render_walk`) pops frames `[type][a][b][c]` off a
stack in linear memory and runs the helper of the frame's type, which
handles the parts it can itself and pushes a frame for each part of a
recursive type, after a frame for itself to resume where it left off when it
has more to do. The stack (`bone:walk_push`, the `bone.walk` globals) grows
by moving to a block twice the size and is dropped with the heap at the start
of an entry call. A walk empties the stack back to where it found it, so a
helper can start one in the middle of another. A value of any depth
therefore compares, hashes and renders without Wasm stack, with 32 bytes of
memory per pending frame. Map keys are looked up, hashed and rendered on
their own, so only keys nested in keys nest walks. Types that are not recursive keep
helpers that call each other directly, as deep as the types are nested.

## Text, lists and maps

The data layer ([data-layer.md](data-layer.md)) is compiled from the IR
constructs; the code is in `compiler/wasm_emit_data.bone` and
`wasm_emit_collections.bone` (runtime routines), `wasm_emit_values.bone`
(literals, indexing, places and intrinsics), `wasm_emit_body.bone` (`for` and
quantifiers) and `wasm_emit_types.bone` (equality and the hash of keys).

- **Text** keeps its representation. Every routine works on bytes, so text
  from the host that is not valid UTF-8 has defined behavior: `bone:text_compare` orders bytewise, `bone:text_length`
  counts the bytes that are not continuation bytes, `bone:text_concat` joins
  bytes and returns the other operand unchanged when one is empty.
  `bone:int_to_text` and `bone:text_to_int` implement `to_text` and `to_int`.
- **Bytes** have the representation of text, so equality, ordering, `+`,
  and the amortized `+=` use the text routines unchanged. A bytes
  literal is allocated at its final size and each element goes through
  `bone:byte_check`, which fails with `BONE-RUNTIME-BYTE-OUT-OF-RANGE` at the
  element outside 0 to 255; `bytes[i]` is `bone:bytes_at`, which checks the
  index as `bone:list_slot` does and loads one byte. `bytes += [a, b]` on a
  local checks every element, then `bone:text_reserve` makes room as
  `bone:text_append` does and the bytes are stored, so no literal is built.
  `to_bytes` returns its argument and `to_text` returns it inside `some` when
  `bone:utf8_valid` accepts it, with one more reference, so neither is
  grown in place while the other holds it. `slice` and `find`
  on bytes are `bone:slice` and `bone:find` without the boundary test.
- **A list literal** `[a, b, c]` is one object with length and capacity
  equal to its element count. `xs + ys` (`bone:list_concat`) is a new list
  with no spare capacity. The first word of a list is reserved: it is
  written 0 and never read, and stays so that a list's layout is the same in
  every version of the module interface. `length` reads the length slot.
  `xs[i]` calls `bone:list_slot`, which compares the index with the length
  unsigned (so a negative index fails too) and returns the element's address;
  a failure goes through `bone:index_failure`, which builds the message
  `index N is out of range for a list of length M` and reports
  `INDEX_OUT_OF_RANGE` at the `xs[i]` span.
- **A map** stores its entries in insertion order and finds them through its
  *index*, which its first word points to: a leaf object `[mask: i64][slot:
  i32…]` of `mask + 1` slots (a power of two, at least 8), each 0 or one more
  than the position of an entry, placed by the hash of the entry's key with
  linear probing. Only the map refers to its index. A map built by the host,
  a copy (`bone:copy` writes 0 there) and a map `remove` returns have none;
  the first lookup in a map with entries builds one at most a quarter full.
  An insertion adds the new entry to the index, or, when the index would be
  more than half full, frees it so that the next lookup builds it twice as
  large; so lookup, insertion and replacement take expected constant time.
  When a map is freed, `bone:children` frees its index. A host writes 0 in
  the first word and never reads it, so a map's layout is the same in every
  version of the module interface.

  Keys are hashed from their type: `Int64`, `Bool` and `()` by value, text and
  bytes by `bone:text_hash` (FNV-1a over the bytes), and records, tuples, enum
  values (tag, then that tag's payload), lists (length, then elements) and
  maps (their count and the sum of their keys' hashes, which does not depend
  on order) by a helper `bone:hash:<type>`, emitted when the type is used, as
  equality's is. Equal values hash alike; the slot is the hash, mixed, under
  the mask. Each concrete map type gets six helpers, emitted when the type is
  used: `bone:map_index:<type>` (builds the index), `bone:map_probe:<type>`
  (the slot of the index that holds a key's entry or that an entry for it
  would take; keys are compared with the key type's `==` helper),
  `bone:map_find:<type>` (the position of a key, or -1; a map without entries
  gets no index), `bone:map_slot:<type>` (the address of a key's value; an
  absent key reports `KEY_NOT_FOUND`, "the map has no entry for this key", at
  the `m[k]` span), `bone:map_insert:<type>` (adds an entry for a key that
  has none, at the end) and `bone:map_remove:<type>` (a new map without the
  key, the others in order, in time linear in the entries; the map itself
  when the key is absent). Map equality looks each key of the left map up in
  the right one. A map literal allocates a map with room for every entry and
  inserts the entries one by one, so a key written twice keeps its first
  position and its last value. `get(m, k)` builds `Option.some(value)` or returns the
  shared `none`; `remove` calls the remove helper; `keys` and `get` on a list
  are ordinary Bone functions in the prelude.
- **`for` and quantifiers** evaluate what they go through once, into locals,
  before the first iteration, which fixes the number of iterations: the
  length or count read at that point, or `end - start` for a non-empty range.
  A byte of a `Bytes` source is loaded unsigned (`i64.load8_u`), so `0xFF`
  is 255. `all` and `any` leave the loop at the first element that decides
  them.

## In-place update

Value semantics says that changing a list in a `var` builds a new list. Built
literally, `xs[i] = v` and `xs += [x]` would copy the whole list each time and
a loop over them would be quadratic. The backend instead writes in place
whenever no other holder of the object can see the write, and copies
otherwise, by one rule: **an object may be written in
place when its reference count is one** (see Memory for the counts). Records,
tuples and enum values are written in place only as steps of a path; lists,
maps, texts and bytes also grow in place.

### Writing through a place

A write `root.a[i].b[k] = v` first evaluates `v` and any index or key, then
walks the path from the local down to the written slot. At each object on the
path, `bone:own(object, shape)` returns the object itself when its count is
one, and otherwise a copy of one level (the slots, each referred-to object
retained) with a count of one, releasing the reference the path held to the
original; the copy is stored back into the slot it was read from. At a map
step whose key the map lacks, the map's insert helper adds the key with room
to spare. The new value is then stored and the slot's old value released.

So the first write after a value was shared copies each object on the path
once; the next writes find them held by the place alone and copy nothing.

### Appending

`xs += more` on a list calls `bone:list_append(list, more)`, which takes over
the place's reference to the list. When the list's count is one and its block
has room, the new elements are stored after the old ones; otherwise the
elements go into a new list with twice the room it needs (at least 4
elements), and the old list is freed (count one, its elements moved) or
released (shared, its elements retained). Appending one element at a time
copies each element a bounded number of times (amortized constant time).
`xs += [a, b]` builds no literal: `bone:list_reserve` makes room for the
elements under the same rule, and they are stored after the old ones.

`p += more` on a text or bytes calls `bone:text_append`: in place when the
count is one and the block of the text's size class has room for the new
bytes, otherwise into a new text with room for twice the result (at least 16
bytes). A size class is the room: there is no separate capacity field, and
nothing about a text's room is kept outside the text. `bytes += [a, b]` checks
every element, makes room with `bone:text_reserve` under the same rule and
stores the bytes, so no literal is built.

These work for every place, including a field, a list element or a map value:
`record.body += "x"` is as cheap as `body += "x"`. When the right-hand side
can assign to the variable the place is in (the IR answers this statically),
`p += more` is evaluated as `p = p + more` with `p` read first.

### Why in-place update is never observable

A value's count is the number of references to it from variables,
parameters, `old(...)` snapshots, values under construction, pending results
and other objects, so a count of one means that only the place being written
can see the object. A value never refers to itself (Values: objects are
built from values that exist, and a write in place stores only into an
object nothing else holds, and the stored value was computed first). So a
write in place only ever changes an object that no other value refers to: no
other variable, record field, list element, `old(...)` snapshot, contract
copy of an argument or caller's value can see the change. Every other write
goes to a copy. The corpus checks this (`list_value_semantics_*`,
`map_value_semantics_*`, `text_append_value_semantics`,
`memory_shared_survives`, among others).

### What it costs

- A list or map passed as an `inout` argument is copied before the callee's
  first write when the call can fail, when the argument is part of a variable
  (`inout order.items`), or when the callee's contract takes `old(...)` of it
  other than as the argument of `length` or `byte_length`: the caller's place
  keeps its reference while the call runs. A function that appends one
  element per such call is therefore quadratic; build the list inside one
  function, or return it. A whole local passed to a call that cannot fail
  gives its reference to the cell (Values), so the callee writes in place.
- A `for` loop over a variable that the body writes copies that variable's
  list or bytes once, since the loop holds it.
- A value passed to a function that changes it is copied first, unless the
  caller's read was its last use of the variable (see Last uses below):
  `state = step(state)` changes the state in place, while
  `next = step(state)` followed by a read of `state` copies it once.

### Runtime routines

The data layer adds these routines to the module, each only when the program
uses it (a routine may pull in the ones it calls): `bone:text_concat`, `bone:text_compare`, `bone:text_length`,
`bone:text_append`, `bone:text_reserve`, `bone:int_to_text`,
`bone:text_to_int`, `bone:index_failure`, `bone:list_slot`,
`bone:list_append`, `bone:list_reserve`, `bone:list_concat` and `bone:text_hash`, plus the six
helpers and the equality helper of each map type used, the equality helper
of each list type compared, and the hash helper of each key type that needs
one. The counting routines (Memory) are part of every module that
allocates. A program that uses none of the data layer gets none of this.
Bytes, list elements and map entries are copied with `memory.copy`: joining
and appending, growing a text, list or map, and the one-level copy before a
shared value is written.

### Limits

- An `inout` list or map is copied once in each call that writes it when
  the call can fail, the argument is part of a variable, or the callee's
  contract takes `old(...)` of it (above).
- A refinement predicate is a function of its own, called where a value of
  its type is constructed. One that constructs its own type, directly or
  through others, is rejected by the recursion check (`BONE-CONTRACT-006`).
  The backend rejects no
  checked program other than for its entry point (`BONE-RUN-001`,
  `BONE-RUN-003`).
- A map key whose type nests map keys of its own type (a key holding a map
  keyed by such values) is compared, hashed and rendered with one walk per
  level of that nesting, on the Wasm stack. Nesting through anything else takes no
  stack (Equality).
- Memory freed during an entry call is reused, but a Wasm memory never
  shrinks: the module keeps the size its largest moment needed until the
  instance is discarded.

## Memory

The module defines and exports one linear memory, `memory`. The default
maximum is 65,536 pages (4 GiB, all a 32-bit memory can address), and `bone
run --max-memory=N` lowers it for a run to N MiB (see Failures). Exhausting
it is a runtime failure, not a trap without a code: `memory.grow` returns -1
and the module reports `VALUE_LIMIT` with the message "memory limit exceeded"
and no span of its own, which the host reports at the entry point. The memory
limit bounds what a run holds at once, not what it builds.

### Header, size classes and shapes

Every heap object is preceded by an 8-byte header at `address - 8`,
`[count: u32][class: u8][shape: u24]`, so the layouts above, which start at
the address a value holds, are unchanged. `bone:alloc(size, shape)` rounds the
object and its header up to a size class (16 and 24 bytes, then four classes
per power of two, 116 classes up to the 4 GiB address space), takes a block
of that class from the class's free list when it has one, and otherwise bumps
the heap pointer, growing memory as needed. The free lists' heads begin
static data; a free block is linked through the object's first slot. Blocks
are never split or merged. A new object has a count of one.

The *shape* is the address (divided by 8) of an entry in static data that
says which slots of the object refer to other counted objects; shapes are
shared between types that have the same one. A shape is a leaf (no counted
slots: texts, bytes, lists of integers), a bitmask of slots (records, tuples,
an enum's payload, function values, capabilities), a list whose elements are
counted, a map whose keys, values or both are counted (a freed map frees its
index too), or an enum, which names the slot shape of each variant's tag. Integers, Booleans and `()` are
not counted; neither are host handles.

Static data (text literals, the shared payload-free enum values, plain
function values) lives below the heap base, each object with a header whose
count is `0xFFFFFFFF`: never counted or freed. `bone_alloc(size: i64) -> i64`
is exported so a host can build values (for example a `Text` result) in guest
memory; it returns such a never-freed object, so what a host builds needs no
counting. The heap is reset, and the free lists emptied (one `memory.fill`),
at the start of each exported entry call.

### Retain and release

`bone:retain(object)` adds one to the count of a counted object.
`bone:release(object)` takes one away; at zero the object is dead and goes to
`bone:free_object`. An object whose shape refers to nothing counted is freed
at once. Any other goes on
the `bone.dead` stack, linked through its count word. Unless a release further
out is already freeing (`bone.freeing`), the stack is then emptied: each dead
object releases what its shape says it refers to, which may push more dead
objects, and its block goes on its free list. Freeing a value of any depth
(a list of a million nested enum values, say) therefore takes no Wasm stack,
and time in proportion to the objects freed. Both routines ignore 0 and the
never-freed count, so they can be applied to any value of a counted type.

### References in generated code

Every expression the emitter lowers yields a reference its consumer owns:
constructing, calling and copying a value out of a variable retain, and every
consumer either stores the reference (into a variable, a slot, a cell, the
result) or releases it. Where an operand is only looked at (`==`, ordering,
`length`, an index, an argument of a call), the emitter reads a variable or a
part of one without retaining it, unless something evaluated alongside could
assign to that variable (the IR answers this statically), in which case it
takes a reference for the duration and releases it after.

- *Parameters are borrowed* unless the function moves them on (below): the
  caller keeps its reference while the call runs, and a callee that stores,
  returns or changes a parameter retains or copies it as for any other
  variable.
- *Locals.* A `let` or `var` binding owns its value, unless it borrows it
  (Borrowed names below); assigning releases the
  old value after storing the new one; the end of a block, a loop iteration,
  a `match` arm, `break`, `continue`, `return` and every failure exit release
  what the left scopes still own. The names a binding test in the condition
  of an `if` or `while`, or in a guard, binds live until the then-branch, the
  loop body or the arm is done, and are released on the way to `else`, out
  of the loop or to the next arm when the condition turns out false; a name
  that was not bound holds 0, which a release ignores. `old(...)` snapshots
  and the entry copies of parameters for `ensures` are owned and released on
  exit.
- *`inout` arguments* go through a cell: the caller stores a reference to the
  argument's value in it, the callee takes it on entry and stores its final
  value back on a normal exit, and the caller writes the cell back to the
  place, releasing the value it held.
- *Failures.* `fail` moves the error into the failure globals; an arm of
  `recover` that binds it releases it after the arm when its type is counted.

### Last uses

A read of a variable that nothing reads after it takes the variable's
reference instead of adding one, and leaves 0 in the variable, which the
releases at the end of its scope ignore (`compiler/wasm_emit_moves.bone`). The rule is
syntactic and errs toward no move. In a block, a read is the last use of a
variable when it is the only mention of the variable in its statement, no
later statement of the block mentions it, the variable's life ends with the
block (it is bound in the block, by the `match` arm or loop the block is the
body of, or it is a parameter and the block is the function's body), and no
loop inside the statement can run the read twice. In `x = e`, a read of `x`
that is the only mention of `x` in `e` is a last use when `e` contains no
`break` or `continue`: `x` is overwritten as soon as `e` has a value, and if
`e` fails, nothing reads `x` again, since a failure either leaves the
function or is recovered by an arm inside `e`, which would be another
mention. A mention is anything that names the variable: a read, a place
written, an `inout` argument.

A plain function (not a method or an operation) *owns* a parameter that its
body moves on, unless it has `ensures` clauses, which read the parameters as
they were passed: its callers pass such a parameter a reference of their own,
by moving it on a last use or retaining it otherwise, and the function
releases the parameter at every exit unless it moved it. A function value's
unit, which callers reach without knowing the function, retains the
arguments for the parameters the function owns. So in

```bone
function step(state: State, value: Int64) -> State effects { pure } {
    var next = state
    next.seen += [value]
    return next
}
```

`state = step(state, index)` hands `step` the only reference to the state,
`var next = state` hands it on to `next`, and the append is in place: the
loop is linear instead of quadratic.

### Borrowed names

A name that is never assigned holds a value without a reference of its own
when something else holds that value for as long as the name is in scope
(`stays` and `stays_in_arms` in `compiler/wasm_emit_body.bone`):

- the names a `for` or a quantifier binds, as the loop holds, or borrows for
  its whole run, the list or map gone through;
- the names a `match` arm binds, when the value matched is a place in a
  variable and nothing in the `match` assigns to the variable;
- the names a `let` or a binding test binds to a place in a variable, or to
  parts of it, when the variable is itself never assigned and no other read
  of it takes its reference (Last uses).

Such a name is not released, and its last use retains. What it names always
has a holder besides it, so a write through a copy still copies: borrowing
changes no value.

### What memory a program needs

What a program holds at once, rounded up to size classes, plus the free
blocks of classes it no longer uses: blocks are not merged, so memory freed
as small objects is not reused for a large one. Appending, inserting and `+=`
on a text grow into twice the room they need, and the outgrown block is
freed. A loop whose live values stay bounded therefore runs in bounded
memory: the corpus cases `memory_text_churn`, `memory_list_churn`,
`memory_map_remove_churn`, `memory_recover_churn`, `memory_loop_rebinding`
and `memory_binding_tests` each build about twice the 256 MiB their Wasm runs
are given (`wasm_max_memory` in `case.json`, which passes `--max-memory` to
the Wasm modes only) and exceed it if reclamation regresses, as each does with
an allocator that never reuses a block; `text_append_in_field`
appends 400,000 times to a text that would be copied each time if in-place
update regressed; `memory_deep_release` frees values nested hundreds of
thousands of levels deep, and `memory_shared_survives` checks that a value
shared before a write keeps its contents.

### Measured

macOS x86-64, Debug build of the compiler, median time of five runs and peak
resident memory of a run in WebAssembly, without and with `-O` (Binaryen's
optimizer, removed with the C back end), before reclamation (`ef2470b`) and
after; the programs are in `tests/stress/memory/` (run
`tests/stress/memory/run.py`), and `lexer` is `examples/lexer` on 4 MB of
input. "limit" is the memory limit failure.

| Program | Wasm before | Wasm after | Wasm `-O` before | Wasm `-O` after |
| --- | --- | --- | --- | --- |
| `list_build` | 0.06 s / 27.2 MB | 0.06 s / 21.7 MB | 0.08 s / 29.4 MB | 0.09 s / 24.2 MB |
| `map_keys` | 0.08 s / 16.5 MB | 0.09 s / 17.3 MB | 0.13 s / 19.0 MB | 0.13 s / 20.0 MB |
| `text_build` | 0.05 s / 20.7 MB | 0.05 s / 20.8 MB | 0.06 s / 22.3 MB | 0.07 s / 22.8 MB |
| `text_churn` | limit | 1.44 s / 16.6 MB | limit | 1.34 s / 18.8 MB |
| `field_append` | limit | 0.05 s / 22.1 MB | limit | 0.08 s / 24.6 MB |
| `state_threading` | limit | 0.05 s / 18.9 MB | limit | 0.07 s / 21.4 MB |
| `deep_chain` | 0.17 s / 255.4 MB | 0.29 s / 22.7 MB | 0.19 s / 257.0 MB | 0.29 s / 24.6 MB |
| `lexer` | 0.47 s / 185.2 MB | 0.47 s / 30.8 MB | 0.51 s / 190.9 MB | 0.51 s / 36.5 MB |

Without last uses, `state_threading` took 7.9 s: each call copied the list it
was given. `deep_chain` spends its extra time freeing 10 million objects that
were never freed before.

## Functions and calls

Each instance becomes one Wasm function taking and returning `i64` values
(result `i64` even for `()`), with parameters in declaration order (receiver
first for methods). The body is compiled inside a result block so `return`
branches to a single epilogue where postconditions are checked.

Contracts are checked as the specification orders them: `requires` is checked on entry, then the
guards of a `fails` clause are tried in written order (a guard that holds
fails the call at once), `old(...)` snapshots are captured after that,
`ensures` is checked on every normal exit, and a refined type's predicate is
checked at construction. A runtime error in the prelude's own code, a violated
`requires` of a prelude function among them, is reported at the call that
entered the prelude: a call from the program's code
that can run the prelude's (a call of a prelude function or operation, or of
an implementation of one, and any call of a function value) stores its span
in the global `bone.call.span` (start * 2^32 + end) and restores the previous
value when it returns, and `bone:fail` reports a span in the prelude at that
span instead. A loop's `invariant` is checked at the top of the
Wasm `loop`, before a `while` condition, so on entry and after every
iteration; its `decreases` measure is evaluated after the condition, into a
local that keeps the value from the body's previous run, with a second local
saying whether there was one. A recursive function (one on a cycle of calls)
keeps the measure of the body that called it: two
globals, `bone.measure.cycle` and `bone.measure`, hold the cycle and measure of
the measured body that is running (cycle 0 for none). Such a function copies
them into locals on entry and clears the cycle while its contracts run,
compares its own `decreases` measure with the caller's after the guards, sets
the globals to its own cycle and measure around its body, and restores the
caller's on every exit. A function on no cycle leaves them alone, so a call that
comes back to the caller's cycle through it, such as `map` calling an open
callback, is compared against the caller's measure. Contracts are evaluated
against the arguments as they were on entry (for `inout` parameters, as they
are after the body): the function keeps entry copies of its other parameters
for its `ensures` clauses.

An implementation method checks its trait method's clauses before its own, in
each of those steps (the IR lists a callable's obligations in that order). The
trait's clauses read the trait method's parameter locals, which the method
maps to the Wasm locals of its own parameters by position; a call on `Self` in
such a clause carries evidence forwarded from no parameter, and resolves to
the method of the same implementation.

Function values and callbacks are called through the function table with
`call_indirect`. Every table entry has the shape `(receiver, parameters...,
call span) -> result`: for a function used as a value it is a small wrapper
that makes the depth check and calls the body; for a bound operation it is the
operation's dispatch function. The call span travels with the call because
the callee, not the caller, knows whether the call counts toward the depth.

A lambda is lowered to a function of its own, instantiated with the type
arguments and evidence of the instance that evaluates the lambda expression,
whose first parameter is its environment. Its value is
`[table index][environment]`, and the environment is an immutable object
`[captured values...]`: the captured values in the order they first occur
in the body, each a reference the environment holds, a captured capability
object or bound operation as any other. A lambda with no captured values is
one shared static object, as a named function's value is.
A lambda is a node of the call graph of its own, and may lie on a cycle.
For each cycle that a lambda is on, three more globals hold the cycle's most
recent activation on the stack: `bone.cycle.N.measured`, whether it is
running its body with a measure or is a lambda passing one on;
`bone.cycle.N.measure`, that measure; and `bone.cycle.N.lambda`, the lambda
it is, as its callable plus one, or 0 for a function. A function on such a
cycle saves all three on entry, sets `lambda` to 0, clears `measured` while
its contracts run, sets the measure around its body, and restores them on
every exit; an entry point clears `measured` and `lambda`. The table entry of
a lambda on a cycle makes the depth check, saves the measure globals and
`lambda`, and stops with `BONE-RUNTIME-DECREASES-VIOLATION` at the lambda
unless `lambda` is 0 or one of the lambdas of the cycle from which the call
graph has a path to this one through lambdas alone. The recursion check
stores that list in the IR (`IrCallable.lambda_predecessors`), and the
module compares `lambda` with each of its entries as constants, so nothing is
searched at run time. A cycle with a lambda on a cycle of lambdas alone,
which only a function that declares `diverge` may contain, also has
`bone.cycle.N.base`, the value of `bone.depth` at its most recent function
activation (0 when none is running), which such a function saves, sets and
restores as it does `lambda`; and each such lambda has `bone.lambda.M.mark`,
the cycle's `base` plus one while it runs. Its table entry also stops when its
mark equals `base` plus one, since it is then running above the cycle's most
recent function activation, and sets and restores the mark around the call.
An entry point clears `base` and the marks. The table entry then sets
`lambda` to itself, sets the measure globals to the cycle and its most recent
measure when there is one, calls the lambda's function with the environment
first, and restores them all. The table entry of a lambda on no cycle leaves the measure
globals alone, as a function on none does. The lambda's body reads its
captured values from the environment as borrowed values; they are released with the environment. No
owner token is needed for a captured list or map: the environment holds a
reference, so a later write to the captured local copies first under the
reference-counting rule. The module interface does not change, since no
function value crosses it.

## `fail`, `try` and `recover`

Failure as an effect (`docs/failure.md`) is compiled without Wasm exception
handling, as a *pending failure* that a failed call leaves behind:

| Global | Holds |
|---|---|
| `bone.pending` (`i64`) | `0`, or one more than the id of the error's concrete type |
| `bone.pending.value` (`i64`) | the error value |
| `bone.pending.start`, `bone.pending.end` (`i32`) | the span of the `fail` statement or guard line |

- `fail e` evaluates `e`, sets the four globals and branches to the function's
  failure exit (`$failed`). That exit checks the pending error against the
  pattern lines of the function's `fails` clause (the tag selects the lines
  about its type and the patterns are matched like `match` patterns), leaves
  the call depth, and returns `0` with the failure still pending. The normal
  epilogue is skipped: no `ensures` check and no write to an `inout` cell.
- Guards are tested after the `requires` checks, in written order:
  `if (condition) { evaluate the error into a local; set bone.pending.value,
  bone.pending.start/.end (the span of the guard line) and bone.pending (the
  tag of the error's concrete type); br $guarded }`. `$guarded` is a block
  around the whole body and around the failure exit's check of the pattern
  lines, so a guard's failure skips the `old(...)` snapshots, the body,
  `ensures`, the `inout` write-back and the pattern-line check, leaves the
  call depth and returns `0` with the failure pending, exactly like a body
  failure after its check. In the dispatch unit of a host operation, which
  has entered no call depth, a guard returns `0` directly with the failure
  pending.
- After every call that can fail the caller tests `bone.pending` before it
  reads the result or copies any `inout` cell back to its argument place,
  which is what leaves the arguments of a failed call unchanged. A call can
  fail when a `try` marks it, when its effect row has a `fails<E>`, or when
  that row is open (a callback of a function with an effect-row parameter).
  A pending failure branches to the `recover` arms of the `try` covering the
  call, or else to the caller's own failure exit.
- `try call recover { arms }` takes the failure off (`bone.pending` is cleared,
  tag and value are kept in locals) and tries the arms in order: an arm
  applies when the tag is that of its pattern's error type, its pattern
  matches the value and its guard holds. If no arm is for the error's type,
  the failure is made pending again and propagates.
- With a success arm, the call's value goes to a local when the call returns;
  the success arm's pattern binds it (or ignores it) and the arm's body is the
  value of the expression. The success arm is skipped when the error arms are
  tried, whatever its pattern's type is in a generic instance.
- The exported entry clears `bone.pending` before the call. If a failure is
  still pending afterwards it calls `bone:unhandled`, which builds the text
  `unhandled failure: …` and reports a runtime failure with code
  `UNHANDLED_FAILURE` at the pending span. Values carry no type at run time,
  so the text is compiled from the static error types: one `bone:render:<type>`
  helper per error type and each type nested in one, chosen by the pending
  tag, over a few shared routines that append bytes, text, quoted text and
  decimal integers to a `Text`. When that `Text` fills its block it moves to
  one twice the size (`bone:render_grow`), since rendering a recursive type
  allocates its walk stack as it goes; running out of memory while it grows
  is the usual `VALUE_LIMIT`. The format is the one in `docs/failure.md`.

The globals are ordinary internal mutable globals, written and read only by
the module's own code, so the optimizer sees every use; nothing about a
pending failure depends on a trap. They exist, with the render routines,
only in modules whose program can fail.

## Failures

A runtime failure (integer overflow, division by zero, `panic`, an index out
of range, an absent map key, a failed
`require`/`ensures`/`fails` clause/refinement, reaching
`unreachable`, an unhandled `fail`, call depth or memory limit) abandons the
entry call:

1. the module stores the failure in exported mutable globals —
   `bone_failure_code` (`i32`, one of the codes in Module interface),
   `bone_failure_span_start` and `bone_failure_span_end` (`i32`, byte offsets
   in the aggregated package source) and `bone_failure_message` (`i64`, a
   `Text` pointer or `0`);
2. it executes `unreachable`.

The host sees a trap, reads the globals, and reports the failure with the whole
message, located through the module's description. The instance stays usable:
the next entry call resets the heap and the failure globals. `bone run`
renders the failure with its message, location and exit status.

Every failure message, including the fixed ones, is a static `Text` in the module, so a host needs no table of messages.

A call-depth counter in a global gives a deterministic `CALL_DEPTH_LIMIT`
failure before the engine's own stack overflows. The
check belongs to the call: the caller evaluates the arguments, then enters
(checking the counter against the limit and reporting the call's span), and the
callee leaves in its epilogue. An intrinsic of a few instructions (a length, a
bitwise operation, a shift by a literal) is written in place of its call: it
checks the counter without adding to it, since it calls nothing. The limit is the exported mutable `i64` global
`bone_call_depth_limit`; `bone build` initializes it to the `bone run` default and
`bone run` sets it from `--max-depth`. The emitter reports an upper bound
on the stack one call level needs, and the host runs the module on a thread
whose stack is sized from that bound and the limit.

Step limits are not compiled into the module. The host enforces `--max-steps`
with engine fuel: a step is one unit of Wasmtime fuel, about one Wasm
instruction, and the default is 160,000,000,000 steps. The engine does not say
where the fuel ran out, so the failure is reported at the entry point, or at
the test in `bone test`. The count depends on the code the compiler emits and
may change when that changes.

The memory limit is not compiled into the module either. `bone run
--max-memory=N`, on a program or on a built module, sets Wasmtime's store
limiter to N MiB once the module is instantiated, so the limit bounds growth
and never refuses the module's initial memory; past it `memory.grow` returns
-1, as at the module's own maximum, and the module reports its memory failure.
Memory a call already grew to is not taken back, so in `bone test`,
where every test runs on one instance, each test has the same limit. Without
the option the memory may grow to the module's maximum.

## Host interface

A capability operation invoked on a host-provided capability becomes an import
in module `bone`, named `<Capability>.<operation>`, taking the capability handle
followed by the operation's arguments and returning its result, all as `i64`
in the representation above. Only operations that are actually reachable are
imported, so a pure program has no imports. The host supplies the prelude's
`Console`, `ErrorConsole`, `Configuration`, `ReadDirectory`, `Directory` and
`Authority` and nothing else, so a built module's imports are among those
listed in Module interface. `Authority.share` is compiled into the module,
never imported.

Each capability operation that is called gets one dispatch function. An operation with a body
runs that body as an ordinary call. An interface's operation compares the
receiver's definition word with each capability that implements the
interface and calls that implementation's dispatch function, whose contract
list checks the interface's clauses before its own; a receiver the host
supplied calls the import, and the dispatch function checks the interface
operation's `requires` and `ensures` around it. An interface the entry point
takes no parameter of, and that no operation of a capability the host serves
mints, is never served by the host, so its dispatch function ends in
`unreachable` rather than an import.

A host function reports a defect by trapping. Before calling an import the
dispatch function stores the call's span in the failure span globals, so the
host only supplies the code and message. An operation whose row has
`fails<E>` gets an outcome object back instead of its result (see Imports):
on tag 0 the dispatch function goes on with the result; on any other tag it
makes the error the pending failure at the call's span, as a `fail` there
would, checks it against the operation's `fails` block and returns, so the
failure propagates to the caller's `try` like any other. A tag of no error
type of the row is `BONE-RUNTIME-TYPE-INVARIANT`.

`bone run` on a program builds the module `bone build` would write, in
memory, and runs it exactly as `bone run module.wasm` runs a built one:
through the module's description, without the compiler's view of the
program. It serves `Console.write`, `ErrorConsole.write`, `Configuration.read`
and the directory operations (the directories through `src/host_files.c`),
and `bone:argument` with the values it read from the program arguments, by
the description's types (`src/entry_arguments.c`); the module checks the
refined values among them itself (see Arguments).

## Module interface

This is the stable interface of a module `bone build` writes: everything a host
must provide and may rely on. It is version 3, the version recorded in the
description below; a change a host could observe changes that number.
Version 2 extends version 1 with outcome objects and the directory imports.
Version 3 changes only the WebAssembly features a module may use, so a host of
version 3 runs modules of all three versions. `bone run module.wasm` is one
host of it, and needs neither the program's source nor the compiler's front
end. A JavaScript host can implement it with the standard `WebAssembly` API
and no WASI. Every value at the boundary is an `i64`, which JavaScript sees as
a `BigInt` (the BigInt integration). `host/bone.mjs` is such a host (see
JavaScript host below).

A module of version 3 may use the WebAssembly 2.0 feature set (mutable
globals, sign-extension operators, non-trapping float-to-int conversions,
multi-value, bulk memory, reference types and fixed-width SIMD), tail calls
(`return_call`) and exception handling with `exnref`. A host's engine must
accept all of them; the minimums are those of exception handling: Chrome 137,
Firefox 131, Safari 18.4, Node.js 24.15 and Wasmtime 49 (`bone run`, which
enables each feature explicitly). Allowing a feature does not mean using it:
modules today use `memory.copy` and `memory.fill` (Memory), and nothing else
beyond WebAssembly 1.0 with exported mutable globals, so older engines with
bulk memory and the BigInt integration (Node.js 16 and later) run them; a
module that later adopts tail calls or exception handling keeps version 3. The
module's memory is a 32-bit memory with a maximum of 65,536 pages (4 GiB); a
host may let it grow less (`--max-memory`, Failures).

### Exports

| Export | Kind | Meaning |
| --- | --- | --- |
| `<entry>` | function `(i64…) -> i64` | the `@entry` function, under its Bone name (the description's `entry`) |
| `memory` | memory | the module's linear memory |
| `bone_alloc` | function `(size: i64) -> i64` | allocates `size` bytes, 8-aligned, on the module's heap and returns their address |
| `bone_failure_code` | mutable `i32` global | `0`, or the code of the failure that ended the call |
| `bone_failure_span_start`, `bone_failure_span_end` | mutable `i32` globals | where the failure happened: byte offsets in the program's aggregated source |
| `bone_failure_message` | mutable `i64` global | the address of the failure's message, a `Text`, or `0` |
| `bone_call_depth_limit` | mutable `i64` global | the call-depth limit; `bone build` sets it to `bone run`'s default, and a host may change it before a call |

### Imports

Every import is in module `bone`, and a module imports only those its entry
point can reach:

| Import | Signature | Meaning |
| --- | --- | --- |
| `bone:argument` | `(position: i64) -> i64` | the value of the entry's data parameter at `position` (counting every parameter from 0) |
| `Console.write` | `(console: i64, text: i64) -> i64` | writes the `Text`'s bytes to standard output and returns `0` |
| `ErrorConsole.write` | `(error_console: i64, text: i64) -> i64` | writes the `Text`'s bytes to standard error and returns `0` |
| `Configuration.read` | `(configuration: i64, key: i64) -> i64` | the value configured for the `Text` key, as an `Option<Text>`: an object `[0]` for none or `[1][text]` for some, built with `bone_alloc` |
| `ReadDirectory.<operation>`, `Directory.<operation>` | `(directory: i64, arguments: i64…) -> i64` | the operation of the specification's Files and directories on the directory, with its `Text` and `Bytes` arguments; returns an outcome object |

The directory operations are `read_text`, `read_bytes`, `entries`, `kind`,
`exists` and `subdirectory` of both capabilities, and `read_only`,
`write_text`, `write_bytes` and `create_directory` of `Directory`. Each but
`read_only` fails with `FileError`, so each returns an _outcome object_ built with `bone_alloc`: `[0][value]` when it
returned `value`, or `[k][error]` when it failed with an error of the k-th
error type of its row (here always `[1][FileError]`). `FileError`,
`EntryKind`, `Entry`, `List<Entry>` and `Option<EntryKind>` use the
representation of any enum, record, list and option (see Values), and
`Bytes` that of `Text`. The module makes a failure the call's own, at the
call's span. `subdirectory` and `read_only` return a capability the host
mints: a handle it chooses, not 0 and not the handle of any other capability
in the same entry call (`bone run` counts them up from 2^32), which the module
boxes as a capability of the operation's result type. A handle is valid until
the entry call returns. A handle that is not one the host gave for that
capability fails with code 5.

`bone build` refuses an entry point that takes any capability other than the
prelude's `Console`, `ErrorConsole`, `Configuration`, `ReadDirectory`,
`Directory` and `Authority`. A root, a parameter of `ReadDirectory` or `Directory`, is bound
by the parameter's `name` when the module runs (`bone run module.wasm
--dir=NAME=PATH`).

`ErrorConsole.write` was added to version 1 on 2026-12-14 without changing
the version: a module that does not take an `ErrorConsole` is exactly what it
was, and a module that does imports `ErrorConsole.write` like any other
operation, so a host written before then refuses it when it instantiates the
module (a missing import) rather than running it differently. `Authority`
was added to version 3 on 2026-12-23 without changing the version: it adds no
import, and a host passes its handle as for any capability parameter.

### Calling the entry

The entry export takes one `i64` per capability parameter, in parameter order:
a handle the host chooses for that capability, which the module passes back
unchanged as the first argument of every import that operates on it (`bone
run` uses the parameter's position, counted from 1). An `Authority` gets a
handle too, though no import operates on it. Every other parameter is
a data parameter: once the call has reset the heap, the module asks for each,
in parameter order, through `bone:argument`, and the host returns the value in
the representation of Values, built in the module's memory with `bone_alloc`.
Text is UTF-8 and is not validated.

Each call to the entry starts from a reset heap, call depth and failure state,
so an instance can be called again; nothing allocated before the call
survives it. The entry returns `0` for an entry declared `-> ()`, and the
returned value for `-> Int64`. A host that runs the module as a program exits
with that value; `bone run` reports `BONE-RUN-002` instead when it is outside 0
through 255.

### Arguments

A host places a refined value as its representation (the value written inside
`Name(…)`) and does not check it: the module does. Once the entry has every
data argument, and before the program's body runs, it checks the refined
values among them: in parameter order, and within a
value depth first in the order the value holds them (a record's fields and a
variant's payload in declaration order, a list's items and a map's entries in
order, a map entry's key before its value), each one's representation before
the refined value itself. The first value whose predicate does not hold ends
the call with code 20, `BONE-RUNTIME-REFINEMENT-VIOLATION`, at the entry
point's declaration, with a message that names the argument and the type:

```text
argument 2 for 'plan: Plan': the predicate of Share does not hold
```

The argument's number is its position among the data parameters, counted from
1, and the parameter is written as the description writes it (a final `List`
parameter is named as itself, whichever argument held the item). A predicate
that fails while it is evaluated (a division by zero, for example) ends the
call with that failure instead, at its own location. A generic refined type is
described as kind 12, so no host can give a value of one.

`bone run` reads the program arguments as values written the way Bone writes
them (`Point { x = 1, y = 2 }`, `Shape.circle(2)`, `[1, 2]`, `["a": 1]`,
`Count(3)`; a `Text` parameter takes the argument as it is), guided by the
description's types, and words its messages with the types' written names.

### Failures

A call that does not return ends in a trap, and the failure globals say why:

- `bone_failure_code` is not `0`: the module reported a failure, at the span in
  the span globals, with the message `bone_failure_message` points to.
- `bone_failure_code` is `0` and an import failed (in JavaScript, threw): the
  module stored the span of the call before calling the import, and the host
  reports its own failure at that span. `bone run` uses the codes 5 and 6
  below for such failures.
- Otherwise the engine stopped the call (for example on exhausted fuel or
  stack), which is not a Bone failure; `bone run` reports running out of fuel as
  the step limit, at the entry.

| Code | Name | Raised by |
| --- | --- | --- |
| 4 | `BONE-RUNTIME-TYPE-INVARIANT` | host: a host operation's result has the wrong type |
| 5 | `BONE-RUNTIME-UNBOUND-OPERATION` | host: an operation on a handle it did not give for that capability |
| 6 | `BONE-RUNTIME-HOST-ERROR` | host: a host operation failed |
| 7 | `BONE-RUNTIME-INTEGER-OVERFLOW` | module |
| 8 | `BONE-RUNTIME-DIVISION-BY-ZERO` | module |
| 9 | `BONE-RUNTIME-STEP-LIMIT` | host: the step limit (engine fuel) ran out |
| 10 | `BONE-RUNTIME-CALL-DEPTH-LIMIT` | module |
| 11 | `BONE-RUNTIME-VALUE-LIMIT` | module: memory exhausted; host: a value does not fit |
| 15 | `BONE-RUNTIME-PANIC` | module |
| 16 | `BONE-RUNTIME-REACHED-UNREACHABLE` | module |
| 17 | `BONE-RUNTIME-REQUIRE-FALLBACK-RETURNED` | module |
| 18 | `BONE-RUNTIME-REQUIRE-VIOLATION` | module |
| 19 | `BONE-RUNTIME-ENSURE-VIOLATION` | module |
| 20 | `BONE-RUNTIME-REFINEMENT-VIOLATION` | module |
| 21 | `BONE-RUNTIME-INTERNAL` | host: an invalid value crossed the boundary |
| 22 | `BONE-RUNTIME-FAILS-VIOLATION` | module |
| 23 | `BONE-RUNTIME-UNHANDLED-FAILURE` | module: a `fail` reached the entry |
| 24 | `BONE-RUNTIME-INDEX-OUT-OF-RANGE` | module |
| 25 | `BONE-RUNTIME-KEY-NOT-FOUND` | module |
| 26 | `BONE-RUNTIME-INVARIANT-VIOLATION` | module |
| 27 | `BONE-RUNTIME-DECREASES-VIOLATION` | module |
| 28 | `BONE-RUNTIME-BYTE-OUT-OF-RANGE` | module |

Codes 2, 3, 12, 13 and 14 are retired and not reused: 12 was
`BONE-RUNTIME-TEXT-LIMIT` and 13 `BONE-RUNTIME-HOST-CALL-LIMIT`, budgets of
the interpreter that no longer exists, and 14 `BONE-RUNTIME-NO-MATCH`, which
exhaustive matching makes unreachable.

`bone run` prints a failure as `bone: runtime error [<name>]
<file>:<line>:<column>: <message>` and exits with status 1.

### Description

The module carries, in a custom section named `bone`, the description of its
program (`compiler/description.bone` writes it, `src/program_description.c` reads
it): what a host needs besides the code,
and nothing of the program's source. Numbers are unsigned LEB128, as in the
WebAssembly binary format; a text is a number, its length in bytes, followed by
that many bytes of UTF-8.

```text
description := version program:text entry:text entry_offset result frame_bytes
               list(parameter) list(type) list(file) source_length list(line)
parameter   := name:text type
type        := kind written:text name:text members
members     := list(variant)                    when kind is enum (8)
             | list(member)                     otherwise
member      := name:text type
variant     := name:text list(member)
file        := path:text start end
list(x)     := count x…
```

- `version` is 3 (a host also reads 1 and 2, which describe programs the same
  way). `program` is the path the program was built from, used in
  messages that name the program. `entry` is the entry point's name and
  export; `entry_offset` is the source offset of its declaration, where a
  failure without a location of its own (one whose span is empty at offset
  0, such as the memory limit) is reported. `result` is 0 for
  `-> ()` and 1 for `-> Int64`. `frame_bytes` is an upper bound on the engine
  stack one level of call depth uses, for a host that sizes its stack (`bone
  run` runs the module on a thread with `frame_bytes` × (limit + 8) bytes
  plus headroom).
- A parameter's or member's `type` is an index into the type table. `kind`
  is 0 `Int64`, 1 `Bool`, 2 `Text`, 3 `()`, 4 tuple (members: the elements),
  5 `List<T>` (member: the element), 6 `Map<K, V>` (members: key and value),
  7 record (members: the fields, named, in declaration order), 8 enum
  (variants in declaration order; a value's tag is the variant's position), 9
  distinct type (member: the representation), 10 refined type that is not
  generic (member: the representation), 11 capability, 12 any other named type
  (a generic refined type among them), 13 a function type, 14 `Bytes`.
  `written` is the type as source writes it (`Map<Text, Int64>`); `name` is a
  named type's own name, without type arguments, and empty otherwise. A
  parameter of kind 11 is a capability parameter (`Console`, `ErrorConsole`,
  `Configuration`, `ReadDirectory`, `Directory` or `Authority`); every other parameter is a
  data parameter.
- `file` is one source file of the program: its path and the bytes
  `[start, end]` it occupies in the aggregated source. `source_length` is the
  length of that source. Each `line` is the distance from the previous line's
  start (the first from 0) to the start of a line that follows a line break
  (LF, CR or CRLF).

A source offset is located as `bone run` locates it: the file is the first
whose `[start, end]` contains it (otherwise `program`, from 0); the line is
one more than the number of line starts after the file's start and at or
before the offset; the column is one more than the offset's distance from the
last of those line starts (or from the file's start). JSON output reports the
offset from the file's start.

### JavaScript host

[host/bone.mjs](../host/bone.mjs) is a host of this interface for Node.js and
browsers: one ES module with no dependencies, using the standard
`WebAssembly` API. It is a top-level directory of its own because it is not
part of the compiler: a program that embeds a built module copies or imports
this one file.

```js
import { instantiate, BoneFailure } from './host/bone.mjs';

const program = await instantiate(bytes, {
    write: (bytes) => { /* a Uint8Array: one Console.write */ },
    writeError: (bytes) => { /* one ErrorConsole.write */ },
    configuration: { mode: 'test' },          // or a Map
    directories: { source: 'notes', out: new Map() },  // paths (Node) or Maps
});
try {
    const result = program.run([42n, 'Ada', { x: 1n, y: 2n }]);   // the entry's result
    const status = program.main([42n, 'Ada', { x: 1n, y: 2n }]);  // or its exit status
} catch (error) {
    if (error instanceof BoneFailure) console.error(String(error));
}
```

- `instantiate(source, options)` compiles and instantiates the module (its
  bytes or a `WebAssembly.Module`) and reads its description. It resolves to
  `{ description, instance, run, main }`; `description` is the decoded custom
  section, with the fields named as above (`entryOffset`, `frameBytes`, and
  `lines` as absolute offsets). An instance serves any number of calls.
- `options.write(bytes)` receives the bytes of each `Console.write`. Without
  it output goes to `process.stdout` in Node and to `console.log`, a line at a
  time, elsewhere. A `write` that throws fails the call with
  `BONE-RUNTIME-HOST-ERROR` and the exception's message.
- `options.writeError(bytes)` receives the bytes of each `ErrorConsole.write`,
  in the same way. Without it they go to `process.stderr` in Node and to
  `console.error`, a line at a time, elsewhere.
- `options.configuration` answers `Configuration.read`: a `Map` or plain
  object from keys to texts (strings, or `Uint8Array`s of bytes). An absent key
  reads `Option.none`.
- `options.directories` grants the roots: a `Map` or plain object from root
  parameter names to roots. A root is a path (Node only), served with
  synchronous `fs` calls under the rules of `bone run`, `lstat` on each
  component, or a `Map` from paths below the root (`'notes/a.txt'`) to
  `Uint8Array`s (files) and `null` (directories), which the program's writes
  update; a directory is also implied by any path below it. A `Map` holds no
  symbolic links. A missing or extra root throws a `TypeError` with `bone
  run`'s message when the entry is called. The Node path checks with `lstat`
  before it opens, so a file swapped for a link in between is a race the C
  host does not have.
- `run(args)` calls the entry. `args` holds one JavaScript value per data
  parameter, in order; as with `bone run`, when the last data parameter is a
  `List`, it takes every value left over, one item each. Values are converted
  by the parameter's described type: `Int64` from a `BigInt` or a safe-integer
  number, `Bool` from a boolean, `Text` from a string (encoded as UTF-8) or a
  `Uint8Array`, `Bytes` from a `Uint8Array`, `()` from `null`, a tuple and a `List` from an array, a `Map`
  from a `Map`, an array of pairs, or (for `Text` keys) a plain object, a
  record from an object with every field, an enum from its variant's name
  (`'none'`) or a one-key object holding the payload (`{ some: [5n] }`), and a
  distinct or refined value from its representation; the module checks the
  refined values (see Arguments). `run` returns the result as a `BigInt` for
  `-> Int64` and `undefined` for `-> ()`.
- `main(args)` calls the entry as `run` does and returns the exit status `bone
  run` would use, a number: 0 for `-> ()`, and the result for an `Int64` from
  0 to 255. Any other `Int64` throws a `BoneFailure` with `code`
  `BONE-RUN-002`, whose `String` is `bone run`'s line `bone: application
  error [BONE-RUN-002] <program>: entrypoint Int64 result is outside 0 through
  255`. A host that runs the module as a program exits with `main`'s result,
  or with 1 on a `BoneFailure` and 2 on a `TypeError`, as `bone run` does.
- A value that does not fit throws a `TypeError` with `bone run`'s message
  less the argument text it quotes (`argument 4 for 'point: Point': field 'y'
  of Point is missing`, or `launch takes 2 arguments, but 1 was given (a:
  Int64, b: Int64)`).
- A failure throws a `BoneFailure`, an `Error` with `code` (the name, such as
  `BONE-RUNTIME-INTEGER-OVERFLOW`), `message`, `file`, `line`, `column` and
  `offset` (from the file's start), located through the description as above.
  `String(failure)` is the line `bone run` prints, without the newline. An
  engine trap that is not a Bone failure (a stack overflow, for example) is
  rethrown as the engine reported it.

The shim does not enforce a step limit or a memory limit: the
`WebAssembly` API cannot lower the maximum of a memory the module defines, so
the memory may grow to the module's own maximum. It runs on the
engine's own stack, so it reports deep recursion as the engine's stack
overflow rather than `BONE-RUNTIME-CALL-DEPTH-LIMIT` when the engine's stack
is the smaller limit; `instance.exports.bone_call_depth_limit` can be lowered.
The `programs_js_host` test runs corpus programs through it under Node and
compares them with `bone run`'s expected output.

## Modules of probes

To try a program's functions on inputs
([design/probes.md](design/probes.md)) the compiler builds a _module of
probes_ from the program's IR (`build_probes` in
`compiler/wasm_emit_probes.bone`). It is internal, as a module of tests is:
`bone build` never writes one, and its interface may change with the compiler.

**Exports.** Besides the memory, the allocator and the failure globals of
every module:

| Export | Meaning |
| --- | --- |
| `probe:N`, function `() -> i64` | calls the callable N, a function declared by name that takes only data (a lambda takes what it captures besides). The input is `name = value, name = value`, a value for each parameter in order; the outcome `returned V`, then `; name = V` for each `inout` parameter, or `failed with E`. Type parameters stand for `Int64` |
| `holds:T`, function `() -> i64` | T is a refined type without type parameters. The input is a list of its values, `[a, b]`; the outcome the position of the first that satisfies the predicate, or their number. When the predicate stops, the outcome is the position it stopped at |
| `test:N`, function `() -> i64` | runs the test N in the running phase alone, without an input, and records the calls it makes; the outcome is their list |
| `bone_probe_text`, mutable `i64` global | the address of the outcome, a `Text`, or 0 |
| `bone_call_depth`, mutable `i64` global | the call depth, which stays as it was where a call stopped |

All three return 0. Values are written as diagnostics write them. The
readers (`compiler/wasm_emit_read.bone`), one for each type an input holds,
take what `bone run` takes inside a program argument, and a text that is no
value of the type ends the call with code 1 and a message that says at which
byte. Reading checks no predicate; what `bone run` checks of a refined
argument is checked in a phase of its own.

**Recorded calls.** `test:N` sets the global `bone.recording`, and every other
export clears it. The body of each function of the root package that takes only
data and is not generic starts with a test of it. When it is set, the arguments
are rendered as they are on entry, before `requires` is checked, and a line
`N name = value, name = value` is added to the outcome, N the function's
callable; what follows N is an input of `probe:N`. Calls by function values,
contract clauses, predicates and methods are calls of the function's body like
any other. In one test, a function's calls are not added when the same line is
there already, when their arguments take more than 65,536 bytes, after its 40th
line, and after its 400th call. The outcome is whole at every moment, so it can
be read after a test that stopped. Rendering takes steps of the test's, so a
module of probes has faster routines for it
(`compiler/wasm_emit_record.bone`), and the same calls are found by hash. A
module of tests has none of this.

**Imports.** At most two, whatever the program does. A function that takes a
capability is not run, so no operation of the host's can be reached, and the
compiler emits none:

- `bone:argument(0)` returns the input, a `Text`;
- `bone:phase(n)` says that a phase begins: 1 checking the refined values, 2
  running, 3 rendering the outcome. A call begins with reading. The host gives
  each phase steps of its own, so what a function may take does not depend on
  the size of its input.

**Calls.** A module is instantiated once, on a thread the host keeps for it.
Each call resets the heap, the call depth, the failure globals and the outcome,
and before it the host makes the memory exactly as large as the call's limit,
with a new instance where the memory is already larger. So a call's outcome
depends on its input and its limits, not on the calls before it. The compiler
also gets the steps the running phase took. A call that
stops leaves its failure and its outcome in the memory, which the host copies
into the compiler's.

Only the module `bone` embeds can have a module of probes run
([design/compiler-host.md](design/compiler-host.md)): `bone contracts --evidence`
does (`compiler/evidence.bone`). `bone --probe PATH TARGET
INPUT [TARGET INPUT ...]`, which no usage text names, prints what each function
or refined type `module::name` does with its input, and with `--recorded`
as TARGET and a function as INPUT the calls the package's tests make to it;
`tests/probes/probes.py` uses it.

## Commands

- `bone build <file.bone|package-directory> -o <out.wasm>` checks the
  program with the front end, then the compiler `bone` embeds writes the
  module, followed by its description (see Module interface).
- `bone run <out.wasm> …` runs such a module from its description alone: no
  source, no front end and no compiler. A module whose description has a
  version other than 1, 2 or 3 is refused.
- `bone run <file.bone|package-directory> …` builds the same module in
  memory and runs it the same way. A construct the backend does not support
  yet is reported as such, and the build fails.
- `bone test …` runs authored tests through the backend: one module
  exports every test (as `test:<callable id>`, since labels are free text),
  in the order of the tests, is compiled and instantiated once, and each
  test is called in turn on that instance with the output `bone test` would
  print. Tests stay independent because every exported call resets the
  module's state. When a test is false, the module leaves in the exported
  global `bone_test_explanation` a `Text` naming the false conjunct and the
  operands of a false comparison (compiler/wasm_emit_tests.bone), which the
  host prints.

`-O` is refused: there is no optimizer yet
([design/bone-wasm-backend.md](design/bone-wasm-backend.md), section 10).

Every build has the backend (the compiler in Bone builds the module,
Wasmtime executes it; see [wasm-toolchain.md](wasm-toolchain.md)).
