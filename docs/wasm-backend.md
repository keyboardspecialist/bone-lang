# Wasm backend

This is the design of the Sol → WebAssembly backend behind `sol build` and
`sol run --wasm`.

## Principle

The backend compiles the same typed IR (`SolIr`, `include/sol/ir.h`) that the
reference interpreter (`src/interpreter.c`) executes, and mirrors the
interpreter's structure construct by construct. The interpreter defines the
semantics; the backend is correct when `sol run --wasm` and `sol run` produce
the same stdout, stderr and exit status for every program. That equivalence is
checked by the program corpus in `tests/programs/` (`tests/programs/run.py`
describes the case format; `wasm-unsupported.txt` lists what is still missing).

There is no intermediate IR between `SolIr` and Binaryen. Sol's control flow is
structured (`if`, `match`, `while`, `loop`, `break`, `continue`, `return`,
`fail`, `try`), so it maps directly onto Wasm blocks and loops.

```text
source → check → SolIr ──► interpreter            (sol run, sol test)
                    └────► src/wasm_emit*.c → Binaryen → module bytes
                                               (sol build, sol run --wasm)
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

Every Sol value is one Wasm `i64`.

| Sol type | Representation |
| --- | --- |
| `Int64` | the integer |
| `Bool` | `0` or `1` |
| `()` | `0` |
| `Text` | pointer to `[length: i64][bytes…]` |
| record, tuple | pointer to one 8-byte slot per field, in declaration order |
| enum (`Option` is an ordinary one) | pointer to `[tag: i64][payload slots…]`; the tag is the variant's ordinal in its declaration (`none`=0, `some`=1) |
| distinct, refined | the representation of the underlying type |
| capability | a root capability is an opaque handle (entry capability parameters are numbered from 1 in parameter order); a derived capability is a pointer to `[root handle][source capability]` |
| function value | pointer to `[function-table index][bound receiver, or 0]`; a plain function's value is one shared static object |

Heap objects are immutable once constructed, so copies, moves and shared
borrows all pass the same `i64`. A value without a payload (`none`, a
field-less enum variant) is one shared static object per tag. Mutation is
expressed on locals:

- `var` locals are Wasm locals.
- Assigning through a place (`p.x = v`, `t.0 += 1`) rebuilds the objects along
  the path and stores the new root in the local.
- An `inout` argument is passed as a pointer to an 8-byte cell. The caller
  stores the current value of the argument place in the cell, calls, then
  assigns the cell's value back to the place. If the call fails, nothing is
  written back because the whole entry call is abandoned. The callee works on
  a local copy and stores it to the cell in its epilogue. A function allocates
  the cells for all its call sites once per activation, so a loop around an
  `inout` call does not grow the heap.

Equality is structural and type-directed: the backend emits one comparison
helper per concrete type on demand.

## Memory

The module defines and exports one linear memory, `memory`. Allocation is a
bump pointer; nothing is freed during an entry call, and the heap is reset at
the start of each exported entry call. Static data (text literals) lives below
the heap base. `sol_alloc(size: i64) -> i64` is exported so a host can build
values (for example a `Text` result) in guest memory. Exhausting the configured
maximum memory is a runtime failure, not a trap without a code: it is reported
as `VALUE_LIMIT` with the message "Wasm memory limit exceeded" and no source
location, since the interpreter has no directly corresponding limit.

This is deliberately simple. Reclaiming memory inside a long-running entry call
is future work; ownership information in the IR makes that possible without a
tracing collector.

## Functions and calls

Each instance becomes one Wasm function taking and returning `i64` values
(result `i64` even for `()`), with parameters in declaration order (receiver
first for methods). The body is compiled inside a result block so `return`
branches to a single epilogue where postconditions are checked.

Contracts follow the interpreter: `requires` is checked on entry, then the
guards of a `fails` clause are tried in written order (a guard that holds
fails the call at once), `old(...)` snapshots are captured after that,
`ensures` is checked on every normal exit, and a refined type's predicate is
checked at construction.
`invariant` and `decreases` are not executed. The interpreter evaluates
contracts against a copy of the arguments taken on entry (refreshed for `inout`
parameters after the body); the function keeps entry copies of its other
parameters for its `ensures` clauses to the same effect.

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
| `sol.pending` (`i64`) | `0`, or one more than the id of the error's concrete type |
| `sol.pending.value` (`i64`) | the error value |
| `sol.pending.start`, `sol.pending.end` (`i32`) | the span of the `fail` statement or guard line |

- `fail e` evaluates `e`, sets the four globals and branches to the function's
  failure exit (`$failed`). That exit checks the pending error against the
  pattern lines of the function's `fails` clause (the tag selects the lines
  about its type and the patterns are matched like `match` patterns), leaves
  the call depth, and returns `0` with the failure still pending. The normal
  epilogue is skipped: no `ensures` check and no write to an `inout` cell.
- Guards are tested after the `requires` checks, in written order:
  `if (condition) { evaluate the error into a local; set sol.pending.value,
  sol.pending.start/.end (the span of the guard line) and sol.pending (the
  tag of the error's concrete type); br $guarded }`. `$guarded` is a block
  around the whole body and around the failure exit's check of the pattern
  lines, so a guard's failure skips the `old(...)` snapshots, the body,
  `ensures`, the `inout` write-back and the pattern-line check, leaves the
  call depth and returns `0` with the failure pending, exactly like a body
  failure after its check. In the dispatch unit of a capability operation (a
  handled operation or a host operation), which has entered no call depth, a
  guard returns `0` directly with the failure pending.
- After every call that can fail the caller tests `sol.pending` before it
  reads the result or copies any `inout` cell back to its argument place,
  which is what leaves the arguments of a failed call unchanged. A call can
  fail when a `try` marks it, when its effect row has a `fails<E>`, or when
  that row is open (a callback of a function with an effect-row parameter).
  A pending failure branches to the `recover` arms of the `try` covering the
  call, or else to the caller's own failure exit, first restoring the handler
  list of any `handle` body it leaves.
- `try call recover { arms }` takes the failure off (`sol.pending` is cleared,
  tag and value are kept in locals) and tries the arms in order: an arm
  applies when the tag is that of its pattern's error type, its pattern
  matches the value and its guard holds. If no arm is for the error's type,
  the failure is made pending again and propagates.
- With a success arm, the call's value goes to a local when the call returns;
  the success arm's pattern binds it (or ignores it) and the arm's body is the
  value of the expression. The success arm is skipped when the error arms are
  tried, whatever its pattern's type is in a generic instance.
- The exported entry clears `sol.pending` before the call. If a failure is
  still pending afterwards it calls `sol:unhandled`, which builds the text
  `unhandled failure: …` and reports a runtime failure with code
  `UNHANDLED_FAILURE` at the pending span. Values carry no type at run time,
  so the text is compiled from the static error types: one `sol:render:<type>`
  helper per error type and each type nested in one, chosen by the pending
  tag, over a few shared routines that append bytes, text, quoted text and
  decimal integers to a `Text` of the diagnostic buffer's size. The format is
  the one in `docs/failure.md`, byte for byte the interpreter's.

The globals are ordinary internal mutable globals, written and read only by
the module's own code, so the optimizer sees every use; nothing about a
pending failure depends on a trap. They exist, with the render routines,
only in modules whose program can fail.

## Failures

A runtime failure (integer overflow, division by zero, `panic`, a failed
`require`/`ensures`/`fails` clause/refinement, an unmatched `match`, reaching
`unreachable`, an unhandled `fail`, call depth or memory limit) abandons the
entry call:

1. the module stores the failure in exported mutable globals —
   `sol_failure_code` (`i32`, the numeric value of the corresponding
   `SolInterpreterCode`), `sol_failure_span_start` and `sol_failure_span_end`
   (`i32`, byte offsets in the aggregated package source) and
   `sol_failure_message` (`i64`, a `Text` pointer or `0`);
2. it executes `unreachable`.

The host sees a trap, reads the globals, and reports the failure. The instance
stays usable: the next entry call resets the heap and the failure globals.
`sol run --wasm` renders the failure through the same code as `sol run`, so the
message, location and exit status are identical.

Every failure message, including the fixed ones the interpreter words itself,
is a static `Text` in the module, so a host needs no table of messages.

A call-depth counter in a global gives a deterministic `CALL_DEPTH_LIMIT`
failure before the engine's own stack overflows. As in the interpreter, the
check belongs to the call: the caller evaluates the arguments, then enters
(checking the counter against the limit and reporting the call's span), and the
callee leaves in its epilogue. The limit is the exported mutable `i64` global
`sol_call_depth_limit`; `sol build` initializes it to the `sol run` default and
`sol run --wasm` sets it from `--max-depth`. The emitter reports an upper bound
on the stack one call level needs, and the host runs the module on a thread
whose stack is sized from that bound and the limit.

Step limits are not compiled into the module. The host enforces `--max-steps`
with engine fuel, which counts Wasm instructions rather than interpreter steps.
`sol run --wasm` grants 16 units of fuel per step, enough that a program within
its step budget in the interpreter is within it here as well; a runaway program
still stops, but at a different point than in the interpreter, and the failure
is reported at the entry point rather than at the expression that exhausted
the budget.

## Host interface

A capability operation invoked on a host-provided capability becomes an import
in module `sol`, named `<Capability>.<operation>`, taking the capability handle
followed by the operation's arguments and returning its result, all as `i64`
in the representation above. Only operations that are actually reachable are
imported, so a pure program has no imports.

The entry point is exported under its Sol name (for example `launch`). Scalar
parameters are passed directly; capability parameters receive their handles.

Each capability operation that is called gets one dispatch function, which
does what the interpreter's `invoke_operation` does: the innermost installed
handler for this operation and this receiver's root wins; otherwise the
operation's body runs as an ordinary call, or the import is called. Installed
handlers form a linked list of heap nodes `[outer][source operation][root]
[provider][provider dispatch index]` headed by a global. A `handle` expression
pushes a node for the dynamic extent of its body and pops it on every way out
(`return`, `fail`, a failed call, `break` and `continue` restore the list
before branching). When
a handler or the host serves an operation, the dispatch function checks the
operation's own `requires` and `ensures` around it.

A host function reports failure by trapping. Before calling an import the
dispatch function stores the call's span in the failure span globals, so the
host only supplies the code and message.

`sol run --wasm` supplies the same host profile as the interpreter: `Console.write`,
`Arguments.count`, `Arguments.get` and `Configuration.read`. The imports are
served by the very callbacks and grants `sol run` registers for the
interpreter, after the interpreter's own admission check, so both back ends
accept and reject the same entry points.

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
  slow`) compares `sol run --wasm -O` and `sol test --wasm -O` with the
  interpreter for every case.
- Inlining merges frames, so the stack bound the emitter reports grows by the
  largest optimized function's locals.
- The output is deterministic: the same request always produces the same
  bytes.

Modules get smaller when inlining has little to do (`tests/conformance/e6`:
3,060 → 2,651 bytes) and somewhat larger when checked arithmetic dominates
(`examples/game_of_life`: 2,187 → 2,468 bytes). A loop of 300 million checked
additions takes 0.31 s instead of 1.08 s, a recursive Fibonacci of 35 takes
0.25 s instead of 0.45 s, both including about 0.13 s of startup (see
[ROADMAP.md](../ROADMAP.md), step 6).

## Commands

- `sol build [-O] <file.sol|package-directory> -o <out.wasm>` writes the
  module.
- `sol run --wasm [-O] …` compiles in memory and executes with the built-in
  host; it accepts the same arguments as `sol run`. A construct the backend
  does not support yet is a compile-time `SOL-WASM-001` diagnostic.
- `sol test --wasm [-O] …` runs authored tests through the backend: one module
  exports every test (as `test:<callable id>`, since labels are free text),
  is compiled and instantiated once, and each test is called in turn on that
  instance with the output `sol test` would print. Tests stay independent
  because every exported call resets the module's state.

`-O` optimizes the module (see Optimization). With `sol run` or `sol test` it
requires `--wasm`; elsewhere it is an unknown option.

The backend is available when the compiler is built with
`SOL_ENABLE_WASM_BACKEND=ON` (Binaryen builds the module, Wasmtime executes it;
see [wasm-toolchain.md](wasm-toolchain.md)).
