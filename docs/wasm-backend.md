# Wasm backend

This is the design of the Bone → WebAssembly backend behind `bone build` and
`bone run --wasm`.

## Principle

The backend compiles the same typed IR (`BoneIr`, `include/bone/ir.h`) that the
reference interpreter (`src/interpreter.c`) executes, and mirrors the
interpreter's structure construct by construct. The interpreter defines the
semantics; the backend is correct when `bone run --wasm` and `bone run` produce
the same stdout, stderr and exit status for every program. That equivalence is
checked by the program corpus in `tests/programs/` (`tests/programs/run.py`
describes the case format; `wasm-unsupported.txt` lists what is still missing).

There is no intermediate IR between `BoneIr` and Binaryen. Bone's control flow is
structured (`if`, `match`, `while`, `loop`, `break`, `continue`, `return`,
`fail`, `try`), so it maps directly onto Wasm blocks and loops.

```text
source → check → BoneIr ──► interpreter            (bone run, bone test)
                    └────► src/wasm_emit*.c → Binaryen → module bytes
                                               (bone build, bone run --wasm)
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
| `List<T>` | pointer to `[owner: i64][length: i64][capacity: i64][elements…]`, one 8-byte slot per element |
| `Map<K, V>` | pointer to `[owner: i64][count: i64][capacity: i64][key, value, key, value…]`, entries in insertion order |
| record, tuple | pointer to one 8-byte slot per field, in declaration order |
| enum (`Option` is an ordinary one) | pointer to `[tag: i64][payload slots…]`; the tag is the variant's ordinal in its declaration (`none`=0, `some`=1) |
| distinct, refined | the representation of the underlying type |
| capability | pointer to `[definition][payload]`: the definition is the capability the value was built as; the payload is the host's opaque handle for a capability the host supplied (entry capability parameters are numbered from 1 in parameter order), the source capability of a wrapper, or `0` for a capability built from nothing |
| function value | pointer to `[function-table index][bound receiver, or 0]`; a plain function's value is one shared static object |

Records, tuples and enum values are immutable once constructed, so copies,
moves and shared borrows all pass the same `i64`. A record update
(`base with { … }`) allocates a new record whose unnamed slots hold what the
base's slots hold; on a refined value the type's predicate is then checked as
at its construction. Lists and maps are
immutable to everyone except the one `var` or `inout` local that owns them,
which may write them in place, and a text is immutable except while it is held
by the one text variable that may grow it (see In-place update); to every
other holder they behave as immutable values too. A value without a payload (`none`, a
field-less enum variant) is one shared static object per tag. Mutation is
expressed on locals:

- `var` locals are Wasm locals.
- Assigning through a place (`p.x = v`, `t.0 += 1`, `xs[i] = v`,
  `m[k].count += 1`) walks the path from the local: each list or map on it is
  written in place once the local owns it, and each record or tuple on it is
  replaced by a copy with one slot changed. The new root is stored in the
  local.
- An `inout` argument is passed as a pointer to an 8-byte cell. The caller
  stores the current value of the argument place in the cell, calls, then
  assigns the cell's value back to the place. If the call fails, nothing is
  written back because the whole entry call is abandoned. The callee works on
  a local copy and stores it to the cell in its epilogue. A function allocates
  the cells for all its call sites once per activation, so a loop around an
  `inout` call does not grow the heap.

Equality is structural and type-directed: the backend emits one comparison
helper per concrete type on demand. Two lists are equal when they have the
same length and equal elements in order; two maps are equal when they have
the same number of entries and every key of the left one is in the right one
with an equal value, whatever the order. Two pointers that are the same
object are equal without looking further.

## Text, lists and maps

The data layer ([data-layer.md](data-layer.md)) is compiled from the same IR
constructs the interpreter executes (`src/interpreter_data.c` defines what
each operation means); the code is in `src/wasm_emit_data.c` (runtime
routines and intrinsics), `src/wasm_emit_body.c` (literals, indexing, places,
`for` and quantifiers) and `src/wasm_emit_types.c` (equality and the map
helpers' key comparison).

- **Text** keeps its representation. Every routine works on bytes, as the
  interpreter does, so text from the host that is not valid UTF-8 behaves the
  same in both back ends: `bone:text_compare` orders bytewise, `bone:text_length`
  counts the bytes that are not continuation bytes, `bone:text_concat` joins
  bytes and returns the other operand unchanged when one is empty.
  `bone:int_to_text` and `bone:text_to_int` implement `to_text` and `to_int`.
- **Bytes** have the representation of text, so equality, ordering, `+`,
  the amortized `+=` and lending use the text routines unchanged. A bytes
  literal is allocated at its final size and each element goes through
  `bone:byte_check`, which fails with `BONE-RUNTIME-BYTE-OUT-OF-RANGE` at the
  element outside 0 to 255; `bytes[i]` is `bone:bytes_at`, which checks the
  index as `bone:list_slot` does and loads one byte. `bytes += [a, b]` on a
  local checks every element, then `bone:text_reserve` makes room as
  `bone:text_append` does and the bytes are stored, so no literal is built.
  `to_bytes` returns its argument and `to_text` returns it inside `some` when
  `bone:utf8_valid` accepts it: a call whose result can hold the argument is
  never lent it, so the two never share room to grow into. `slice` and `find`
  on bytes are `bone:slice` and `bone:find` without the boundary test.
- **A list literal** `[a, b, c]` is one object with owner 0, length and
  capacity equal to its element count. `xs + ys` (`bone:list_concat`) is a new
  list with owner 0 and no spare capacity. `length` reads the length slot.
  `xs[i]` calls `bone:list_slot`, which compares the index with the length
  unsigned (so a negative index fails too) and returns the element's address;
  a failure goes through `bone:index_failure`, which builds the message
  `index N is out of range for a list of length M` and reports
  `INDEX_OUT_OF_RANGE` at the `xs[i]` span.
- **A map** stores its entries in insertion order. Each concrete map type gets
  four helpers, emitted when the type is used: `bone:map_find:<type>` (the
  position of a key, or -1), `bone:map_slot:<type>` (the address of a key's
  value; an absent key reports `KEY_NOT_FOUND`, "the map has no entry for this
  key", at the `m[k]` span), `bone:map_insert:<type>` (adds an entry for a
  key that has none, at the end) and `bone:map_remove:<type>` (a new map
  without the key, owner 0, the others in order; the map itself when the key
  is absent). Keys are compared with the key type's `==` helper, one key
  after another, so lookup is linear in the number of entries; there is no
  hashing. A map literal allocates a map with room for every entry and inserts
  the entries one by one, so a key written twice keeps its first position and
  its last value. `get(m, k)` builds `Option.some(value)` or returns the
  shared `none`; `remove` calls the remove helper; `keys` and `get` on a list
  are ordinary Bone functions in the prelude.
- **`for` and quantifiers** evaluate what they go through once, into locals,
  before the first iteration, which fixes the number of iterations: the
  length or count read at that point, or `end - start` for a non-empty range.
  `all` and `any` leave the loop at the first element that decides them.

## In-place update

Value semantics says that changing a list in a `var` builds a new list. Built
literally, `xs[i] = v` and `xs += [x]` would copy the whole list each time and
a loop over them would be quadratic. The backend instead writes in place
whenever no other holder of the object can see the write, and copies
otherwise. Lists and maps are the only heap objects ever written in place; a
text is grown in place in one case only (see Text growth). Records, tuples and
enum values are never written after construction.

### Owner tokens

Every `var` local and every `inout` parameter whose type can hold a list or
map (a list or map type, or a record, tuple, enum or distinct type with one
somewhere inside) has a hidden Wasm local holding its *token*: a number taken
from the global counter `bone.owner`, so no two locals ever hold the same
token. Tokens start at 1; a new object that no local has taken yet has owner
0. Declaring such a `var`, and entering a function for each such `inout`
parameter, gives the local a fresh token, under which nothing is its to write
yet.

The rule: **an object may be written in place only through the local whose
token is in the object's owner field.** A write `root.a[i].b[k] = v` walks the
path from the local down to the written slot:

- at each list or map on the path, `bone:list_own` or `bone:map_own` returns
  the object itself when its owner is the local's token, and otherwise a
  shallow copy (the element slots, not what they point to) stamped with the
  token; the slot that pointed to the old object is updated on the way back
  up;
- each record or tuple on the path is rebuilt with the one slot changed,
  unless the slot already holds what it held, in which case the record stays
  the one it was;
- the element (a list's, after its bounds check) or the map value is then
  stored in place. `m[k] = v` with a key the map lacks first inserts the key
  through the insert helper, which grows a full map into a copy the token
  owns with twice the room.

So the first write after a token change copies each list and map on the path
once; the next writes through the same local find them owned and copy
nothing.

### Giving a value away

Whenever a value that can hold a list or map is read out of such a local in a
way that could let something else keep it (`let b = xs`, `r.items = xs`,
`[xs]`, a `return`, passing it to a function that may return or store it,
passing it as an `inout` argument, a `for` loop's source), the local takes a
fresh token. Everything the local owned is thereby frozen: the old token is
held by no local any more, so neither the local nor the new holder can ever
write those objects in place again. Both see the same immutable objects, and
the next write through either one copies first. A plain assignment of a new
value to the local (`xs = ys`) needs no new token: the value came from
somewhere else, and its objects carry another owner.

### Lending

A read that only looks at the value is *lent* and keeps the token, since the
value cannot outlive the construct that reads it:

- `==`, `!=` and the ordering operators;
- list `+`, which always builds a new list and keeps neither operand;
- the source of a quantifier, whose body is pure and cannot write the local;
- an argument to a call that cannot keep it: one whose result type, error
  types and `inout` arguments cannot hold a list or map (for example
  `length(xs)`, or a predicate over a list). Enum and distinct constructors,
  calls through an effect-row parameter, and method calls with an exclusive
  receiver that can hold one are never lending calls. Functions have no state
  of their own to keep a value in.

A lend is not used when another operand evaluated alongside could assign to
the same local (the IR answers that statically), since the lent value would
then be read after a write. A `for` loop's source is not lent: the loop holds
the list while the body may write the variable, so the first such write
copies, once, and later writes in the body go to the copy.

### Appending

`xs += more` reads the list first, saves the token, and puts a fresh *marker*
token in the local while the right-hand side runs. Afterwards the token is
still the marker only if nothing in the right-hand side wrote through the
local or kept the list; then the saved token is restored. If, in addition,
the place still holds the list read before, `bone:list_append` extends it: in
place when the local owns it and it has room, otherwise into a new list the
local owns with twice the room it needs (at least 4 elements), so appending
one element at a time copies each element a bounded number of times
(amortized constant time). In every other case the result is
`bone:list_concat` of the list read before and the new elements, which is
exactly `p = p + more` with `p` read first.

### Text growth

A `var` local or `inout` parameter of type `Text` has a hidden local holding
the address its text may grow to, or 0 when it may not. `name += more` calls
`bone:text_append`, which writes the new bytes after the old ones when they fit
below that address and updates the length in place; otherwise it allocates a
new text with room for twice the resulting length (at least 16 bytes) and
records the new limit (passed back in the global `bone.text.spare`). Any read
of the variable that could let something keep the text, and any other
assignment to it, resets the address to 0. Lending follows the rules above,
except that the `+` of texts is not a lending construct, because joining with
an empty text returns the other operand itself. When the right-hand side of
`+=` can assign to the variable, nothing is done in place and a new text is
built. A text in a field, list element or map value is not grown in place:
`record.body += "x"` builds a new text each time.

### Why in-place update is never observable

The invariant is: *an object whose owner field equals a local's current token
is reachable only through that local.* It holds when the object is stamped,
because `own`, `append` and the insert helper stamp only an object they have
just allocated, or one already owned by that token. It is kept, because every
way a value leaves the local without being lent (a read that copies the
pointer anywhere else, or an `inout` argument) first gives the local a fresh
token, and no other local ever receives that old token, so it ceases to
match any owner field anywhere. A lent read ends before anything can write
through the local, and it was checked statically that nothing alongside it
can. Objects built by literals, `+`, `remove` and the runtime routines start
with owner 0, which no local holds.

Texts follow the same argument with the spare-room address in place of the
token: a text variable has a non-zero address only right after
`bone:text_append` allocated or grew the text for that variable, and every read
that could let the text be kept elsewhere, and every other assignment, resets
the address before anything else can hold the text. Growing the text in place
rewrites its length and writes bytes beyond it, which only that variable can
see.

So a write in place only ever changes an object that no other value refers
to: no other variable, record field, list element, `old(...)` snapshot,
contract copy of an argument or caller's value can see the change. Every
other write goes to a copy. The result is exactly the semantics of immutable
values, which is what the interpreter implements with reference-counted,
copy-on-write storage, and the corpus checks the two against each other
(`list_value_semantics_*`, `map_value_semantics_*`,
`text_append_value_semantics`, among others).

### What it costs

- A list or map passed as an `inout` argument: the callee's parameter takes a
  fresh token on entry, so the callee copies the list before its first write,
  in every call; the caller receives the callee's object back, owned by the
  callee's token, and copies it again before its own next write. A function
  that appends one element per call to an `inout` list is therefore
  quadratic; build the list inside one function, or return it. (The
  interpreter also copies once per call.)
- A `for` loop over a variable that the body writes copies that variable's
  list once.
- Records, tuples and enum values on a written path are rebuilt (they are
  small); the lists and maps below them are not copied again once owned.

### Runtime routines

The data layer adds these routines to the module, each only when the program
uses it (a routine may pull in the ones it calls): `bone:copy_bytes`,
`bone:text_concat`, `bone:text_compare`, `bone:text_length`, `bone:text_append`,
`bone:int_to_text`, `bone:text_to_int`, `bone:index_failure`, `bone:list_slot`,
`bone:list_own`, `bone:list_append`, `bone:list_concat` and `bone:map_own`, plus
the four helpers and the equality helper of each map type used, and the
equality helper of each list type compared. The globals `bone.owner` and
`bone.text.spare` exist only in modules that hand out tokens or grow texts. A
program that uses none of the data layer gets none of this.

### Measured

macOS x86-64, Debug build of the compiler, time and peak resident memory of
`bone run`, `bone run --wasm` and `bone run --wasm -O`:

| Program | Interpreter | Wasm | Wasm `-O` |
| --- | --- | --- | --- |
| build a 200,000-element `List<Int64>` with `+=`, then rewrite every element by index twice | 1.87 s / 23 MB | 0.15 s / 28 MB | 0.17 s / 30 MB |
| 4,000 `Int64` keys inserted and each value updated, plus 1,000 `Text` keys | 0.29 s / 8 MB | 0.18 s / 17 MB | 0.23 s / 19 MB |
| 400,000 text `+=` building 2.2 MB | 0.92 s / 19 MB | 0.15 s / 25 MB | 0.16 s / 27 MB |

With 400,000 list elements the first case takes 0.18 s in Wasm (3.5 s in the
interpreter): linear. The map case is quadratic in the number of entries,
because lookup is linear. The corpus cases `list_large_build_and_update`,
`map_large_build_and_update` and `text_large_build` time out or exceed the
memory limit if in-place update regresses.

### Limits

- Map lookup is linear; there is no hashing.
- An `inout` list or map is copied on each call that writes it (above).
- A text in a field, list element or map value is rebuilt by each `+=`.
- Nothing is freed during an entry call (see Memory).
- A refinement predicate that constructs a value of its own type is rejected
  with `BONE-WASM-001`; the interpreter reports the call-depth limit at run
  time. No corpus case is rejected by the backend
  (`tests/programs/wasm-unsupported.txt` is empty).
- Equality and the rendering of an unhandled failure's value make one helper
  call per level of nesting of the value, on the Wasm stack, which is sized
  from the call-depth limit. With the default limit a value about 200,000
  levels deep compares and renders; one much deeper than that, built by a
  loop rather than by recursion, exhausts the stack, which is reported as an
  internal error. The interpreter walks values without recursing and has no
  such bound.

## Memory

The module defines and exports one linear memory, `memory`. Allocation is a
bump pointer; nothing is freed during an entry call, and the heap is reset at
the start of each exported entry call. Static data (text literals) lives below
the heap base. `bone_alloc(size: i64) -> i64` is exported so a host can build
values (for example a `Text` result) in guest memory. Exhausting the configured
maximum memory is a runtime failure, not a trap without a code: it is reported
as `VALUE_LIMIT` with the message "Wasm memory limit exceeded" and no source
location, since the interpreter has no directly corresponding limit.

This is deliberately simple. Reclaiming memory inside a long-running entry call
is future work; ownership information in the IR makes that possible without a
tracing collector. The default maximum is 16,384 pages (1 GiB).

Since nothing is freed, what matters is how much a program allocates:

- literals, list `+`, `remove`, `to_text`, `get` on a map (an
  `Option.some`) and text `+` (unless one side is empty) allocate a new object
  each time;
- a write through a `var` or `inout` local allocates a shallow copy of each
  list or map on the path that the local does not own yet (see In-place
  update), and a new record or tuple for each one on the path whose slot
  changes;
- appending to a list, inserting into a map and `+=` on a text variable
  allocate only when the object is full or not the local's, and then double
  the room, so the total allocated stays within a constant factor of the final
  size;
- the abandoned objects stay allocated until the entry call ends, so a loop
  that keeps producing new texts or lists (for example `text = text + piece`,
  or `+=` on a text held in a record field) grows memory with every
  iteration.

The memory limit is the Wasm counterpart of the interpreter's value and text
budgets; a program near the limit in Wasm need not be near those budgets in
the interpreter, and the other way round.

## Functions and calls

Each instance becomes one Wasm function taking and returning `i64` values
(result `i64` even for `()`), with parameters in declaration order (receiver
first for methods). The body is compiled inside a result block so `return`
branches to a single epilogue where postconditions are checked.

Contracts follow the interpreter: `requires` is checked on entry, then the
guards of a `fails` clause are tried in written order (a guard that holds
fails the call at once), `old(...)` snapshots are captured after that,
`ensures` is checked on every normal exit, and a refined type's predicate is
checked at construction. A prelude function's violated `requires` is reported
at its call, as in the interpreter: each call of one stores the call's span in
the global `bone.call.span` (start * 2^32 + end), and the function copies it
into a local on entry, before a clause can call anything. A loop's `invariant` is checked at the top of the
Wasm `loop`, before a `while` condition, so on entry and after every
iteration; its `decreases` measure is evaluated after the condition, into a
local that keeps the value from the body's previous run, with a second local
saying whether there was one. A recursive function (one on a cycle of calls)
keeps, as the interpreter does, the measure of the body that called it: two
globals, `bone.measure.cycle` and `bone.measure`, hold the cycle and measure of
the measured body that is running (cycle 0 for none). Such a function copies
them into locals on entry and clears the cycle while its contracts run,
compares its own `decreases` measure with the caller's after the guards, sets
the globals to its own cycle and measure around its body, and restores the
caller's on every exit. A function on no cycle leaves them alone: anything it
calls on the caller's cycle would put it on that cycle too. The interpreter evaluates
contracts against a copy of the arguments taken on entry (refreshed for `inout`
parameters after the body); the function keeps entry copies of its other
parameters for its `ensures` clauses to the same effect.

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
  decimal integers to a `Text`. That `Text` is the last allocation and
  rendering allocates nothing else, so it grows by allocating past its end
  and holds the whole message; running out of memory while it grows is the
  usual `VALUE_LIMIT`. The format is the one in `docs/failure.md`, byte for
  byte the interpreter's.

The globals are ordinary internal mutable globals, written and read only by
the module's own code, so the optimizer sees every use; nothing about a
pending failure depends on a trap. They exist, with the render routines,
only in modules whose program can fail.

## Failures

A runtime failure (integer overflow, division by zero, `panic`, an index out
of range, an absent map key, a failed
`require`/`ensures`/`fails` clause/refinement, an unmatched `match`, reaching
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
renders the failure through the same code for both back ends, so the
message, location and exit status are identical.

Every failure message, including the fixed ones the interpreter words itself,
is a static `Text` in the module, so a host needs no table of messages.

A call-depth counter in a global gives a deterministic `CALL_DEPTH_LIMIT`
failure before the engine's own stack overflows. As in the interpreter, the
check belongs to the call: the caller evaluates the arguments, then enters
(checking the counter against the limit and reporting the call's span), and the
callee leaves in its epilogue. The limit is the exported mutable `i64` global
`bone_call_depth_limit`; `bone build` initializes it to the `bone run` default and
`bone run --wasm` sets it from `--max-depth`. The emitter reports an upper bound
on the stack one call level needs, and the host runs the module on a thread
whose stack is sized from that bound and the limit.

Step limits are not compiled into the module. The host enforces `--max-steps`
with engine fuel, which counts Wasm instructions rather than interpreter steps.
`bone run --wasm` grants 16 units of fuel per step, enough that a program within
its step budget in the interpreter is within it here as well; a runaway program
still stops, but at a different point than in the interpreter, and the failure
is reported at the entry point rather than at the expression that exhausted
the budget.

## Host interface

A capability operation invoked on a host-provided capability becomes an import
in module `bone`, named `<Capability>.<operation>`, taking the capability handle
followed by the operation's arguments and returning its result, all as `i64`
in the representation above. Only operations that are actually reachable are
imported, so a pure program has no imports. The host supplies the prelude's
`Console`, `ErrorConsole`, `Configuration`, `ReadDirectory` and `Directory`
and nothing else, so a built module's imports are among those listed in
Module interface.

Each capability operation that is called gets one dispatch function, which
does what the interpreter's `run_operation` does. An operation with a body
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

`bone run --wasm` builds the module `bone build` would write, in memory, and
runs it exactly as `bone run module.wasm` runs a built one: through the
module's description, without the compiler's view of the program. It serves
`Console.write`, `ErrorConsole.write`, `Configuration.read` and the directory
operations with the callbacks `bone run` gives the interpreter (the
directories through `src/host_files.c`, so the two back ends agree by
construction), and `bone:argument` with the values it read from the program
arguments, by the description's types, with the reader the interpreter uses
(`src/entry_arguments.c`); the module checks the refined values among them
itself (see Arguments). Both back ends therefore accept and reject the same
arguments with the same messages.

## Module interface

This is the stable interface of a module `bone build` writes: everything a host
must provide and may rely on. It is version 2, the version recorded in the
description below; a change a host could observe changes that number.
Version 2 extends version 1 with outcome objects and the directory imports,
and a host of version 2 runs modules of both versions. `bone
run module.wasm` is one host of it, and needs neither the program's source nor
the compiler's front end. A JavaScript host can implement it with the standard
`WebAssembly` API and no WASI: the module uses WebAssembly 1.0 with exported
mutable globals, and every value at the boundary is an `i64`, which
JavaScript sees as a `BigInt` (the BigInt integration, in Node.js 16 and
later and in current browsers). `host/bone.mjs` is such a host (see JavaScript
host below).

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
prelude's `Console`, `ErrorConsole`, `Configuration`, `ReadDirectory` and
`Directory`. A root, a parameter of `ReadDirectory` or `Directory`, is bound
by the parameter's `name` when the module runs (`bone run module.wasm
--dir=NAME=PATH`).

`ErrorConsole.write` was added to version 1 on 2026-12-14 without changing
the version: a module that does not take an `ErrorConsole` is exactly what it
was, and a module that does imports `ErrorConsole.write` like any other
operation, so a host written before then refuses it when it instantiates the
module (a missing import) rather than running it differently.

### Calling the entry

The entry export takes one `i64` per capability parameter, in parameter order:
a handle the host chooses for that capability, which the module passes back
unchanged as the first argument of every import that operates on it (`bone
run` uses the parameter's position, counted from 1). Every other parameter is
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
values among them, as the interpreter does: in parameter order, and within a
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
  reports its own failure at that span. `bone run` uses the codes 5, 6 and 13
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
| 9 | `BONE-RUNTIME-STEP-LIMIT` | host: its step budget (engine fuel) ran out |
| 10 | `BONE-RUNTIME-CALL-DEPTH-LIMIT` | module |
| 11 | `BONE-RUNTIME-VALUE-LIMIT` | module: memory exhausted; host: a value does not fit |
| 13 | `BONE-RUNTIME-HOST-CALL-LIMIT` | host: its budget of host calls ran out |
| 14 | `BONE-RUNTIME-NO-MATCH` | module |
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

`bone run` prints a failure as `bone: runtime error [<name>]
<file>:<line>:<column>: <message>` and exits with status 1.

### Description

The module carries, in a custom section named `bone`, the description of its
program (`src/program_description.c`): what a host needs besides the code,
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

- `version` is 1. `program` is the path the program was built from, used in
  messages that name the program. `entry` is the entry point's name and
  export; `entry_offset` is the source offset of its declaration, where a
  failure without a location of its own is reported. `result` is 0 for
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
  `Configuration`, `ReadDirectory` or `Directory`); every other parameter is a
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

The shim does not enforce a step or host-call budget, and runs on the
engine's own stack, so it reports deep recursion as the engine's stack
overflow rather than `BONE-RUNTIME-CALL-DEPTH-LIMIT` when the engine's stack
is the smaller limit; `instance.exports.bone_call_depth_limit` can be lowered.
The `programs_js_host` test runs corpus programs through it under Node and
compares them with `bone run`'s expected output.

## Optimization

The emitted code is deliberately naive: every checked operation calls a small
runtime routine, every value is an `i64`, locals are never reused. With `-O`
the validated module goes through Binaryen's standard pipeline, is validated
again, and is then serialized; without it the module is written as emitted.

- The level is `-O3` with shrink level 0. `-O3` is the level at which Binaryen
  inlines small call-free functions, which is what removes the runtime calls;
  any shrink level turns that inlining off. The size limit for that inlining is
  raised from Binaryen's 20 expressions to 40, since a checked arithmetic
  routine with its failure path inlined is about 30.
- `trapsNeverHappen` stays off. A failure's stores to the exported failure
  globals are therefore kept and stay ordered before its `unreachable`, as do
  the call-depth accounting and the heap reset at entry. The corpus checks
  this: `programs_wasm_optimized` (`run.py --wasm-optimized`, labels `cli wasm
  slow`) compares `bone run --wasm -O` and `bone test --wasm -O` with the
  interpreter for every case.
- Inlining merges frames, so the stack bound the emitter reports grows by the
  largest optimized function's locals.
- The output is deterministic: the same request always produces the same
  bytes.

When step 6 turned the optimizer on, modules got smaller when inlining had
little to do (`tests/conformance/e6`: 3,060 → 2,651 bytes) and somewhat larger
when checked arithmetic dominated (`examples/game_of_life`, then written
without lists: 2,187 → 2,468 bytes). A loop of 300 million checked additions
takes 0.31 s instead of 1.08 s, a recursive Fibonacci of 35 takes 0.25 s
instead of 0.45 s, both including about 0.13 s of startup (see
[ROADMAP.md](../ROADMAP.md), step 6). With the data layer, module bytes
without and with `-O` are 5,133 → 4,821 for `examples/game_of_life` (now over
lists) and 13,393 → 12,587 for `examples/ledger`.

`-O` keeps the in-place update and text growth described above unchanged: the
owner tokens, the spare-room address and the global counter are ordinary
locals and internal globals, so the optimizer sees every use. The corpus runs
under both modes.

## Commands

- `bone build [-O] <file.bone|package-directory> -o <out.wasm>` writes the
  module, followed by its description (see Module interface).
- `bone run <out.wasm> …` runs such a module from its description alone: no
  source, no front end and no Binaryen. A module whose description has a
  version other than 1 or 2 is refused.
- `bone run --wasm [-O] …` builds the same module in memory and runs it the
  same way; it accepts the same arguments as `bone run`. A construct the
  backend does not support yet is a compile-time `BONE-WASM-001` diagnostic.
- `bone test --wasm [-O] …` runs authored tests through the backend: one module
  exports every test (as `test:<callable id>`, since labels are free text),
  is compiled and instantiated once, and each test is called in turn on that
  instance with the output `bone test` would print. Tests stay independent
  because every exported call resets the module's state.

`-O` optimizes the module (see Optimization). With `bone run` or `bone test` it
requires `--wasm`; elsewhere it is an unknown option.

The backend is available when the compiler is built with
`BONE_ENABLE_WASM_BACKEND=ON` (Binaryen builds the module, Wasmtime executes it;
see [wasm-toolchain.md](wasm-toolchain.md)).
