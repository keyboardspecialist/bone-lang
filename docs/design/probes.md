# Design: probes

Status: decided by the owner on 2026-12-20, with the recommendations of
section 12 accepted except two. Methods (question 6) wait until after v0.1.
The compiler does not call modules through a `Directory` (question 7): it
gets a capability of its own that no other program is given, designed in
[compiler-host.md](compiler-host.md). Stage 1 is built; what it found wrong in
this design is corrected in place and listed in section 13. Stage 2 is built
too (section 14), stage 3, with which `bone contracts --evidence` is back
(section 15), stage 4, with which `bone diff` runs functions again
(section 16), and stage 5, with which `bone patch` rejects again (section
17); after it, unchanged functions that take a type that accepts more values
are checked (section 18). Probes are stage 7
of [retire-c-front-end.md](retire-c-front-end.md) (section 4.4).

A _probe_ is one call of one function of a package, on an input nobody wrote
into the program for that purpose: a call a test makes, or a generated value.
Probes bring back `bone contracts --evidence`, the `contract honored`,
`contract broken` and `behavior:` lines of `bone diff` and `bone patch`, and
the rejection of a patch that newly breaks a contract.

## 1. Summary

- **The compiler drives, the module runs.** The embedded compiler builds a
  _module of probes_ from the IR it already has: one export for each function
  to run and one for each test. It chooses the inputs, shrinks them, compares
  the outcomes and writes the report, all in Bone. The host only loads the
  module and makes the calls, about 250 lines of C.
- **Inputs and results cross as Bone literal text**, the form diagnostics
  show and entry arguments are read in. The writers exist
  (`bone:render:<type>`). The readers are new, one per type, written by the
  back end, and can later replace the argument reader in C
  (`src/entry_arguments.c`).
- **The specification already decides most of the feature** (section 2). This
  design follows it, and departs from the old C code in three places where
  that code did not: functions that take `Bytes` are run, an input on which
  the new version does not finish is not a difference, and a function whose
  result cannot be compared is not called the same.
- **Not everything has to be run.** An unchanged function that reaches no
  changed declaration cannot behave differently. Leaving those out cuts the
  runs of the twenty recorded review changes from 130 to 150 functions to
  between 6 and 74. Every function the C version reported on is among them.
- **Cost, estimated from measured parts:** a small package's `bone diff` goes
  from 0.08 s to about 0.2 s and `examples/json`'s from 0.18 s to about 0.4 s.
  A 3,400-line package's goes from 0.6 s to between 1.2 and 2.3 s; the C
  version took 6 to 10 s on it. `compiler/`'s gains about 3 to 4 s.
- **Methods later; capabilities and function values not now.** In the
  packages measured only entry points and a few helpers take a capability,
  and only two functions take a function value.
- Seven stages, the last (methods) after v0.1, about 3,000 lines of Bone and 250 of C in all.

## 2. What the specification decides

`@evidence-status`, `@bone-diff`, `@diff-inputs` and `@bone-patch` describe
the feature and mark it "Not supported in this version". These are settled,
and this design satisfies them:

| Subject | Decided |
| --- | --- |
| Which functions | `--evidence`: each function that states a `requires`, `ensures` or `fails` clause. `diff`: each changed or added top-level function against its contract; every top-level function both versions have with the same signature, compared. `patch`: as `diff`, on the patched package |
| Not run | A function that takes a capability or a function, one with a type parameter that has a trait bound, one for which no input satisfied `requires`; methods. A type parameter without a bound is given `Int64` |
| Test calls | The tests of both versions run once; up to 40 distinct calls of each top-level function are kept, direct or not, also from a test that fails; the values inside them are kept by type |
| Generated inputs | Up to 200, distinct. The first 40 from boundary values, among them those a refinement states; then random ones, from small values, literals of the function, its callees and both programs, and values the input already holds; records and enum values also from the tests or from calling a function that returns the type |
| Refused inputs | One that `requires` refuses is discarded, by the old version's `requires` in the comparison; one that only the new version refuses is a difference |
| Limits | "A call may take 1,600,000 steps (@execution-limits); an input on which the function does not finish is discarded" |
| Outcomes | Broken: the run stopped on a contract (own `ensures` or `fails`, a refinement, the `requires` or `ensures` of something it calls, a loop clause). Defect: a stop no contract describes. An error the contract allows honors it |
| Compared | The value returned with what each `inout` argument holds afterward, the error, or the defect |
| As before | An input the new version stops on is given to the old one; a stop in the same way is `as before the change` and does not reject a patch |
| Shrinking | Integers toward 0; texts, lists and maps shorter (keys kept); enum values to variants with fewer fields; kept only while it fails in the same way at the same place; at most 500 runs; counts are of the inputs generated |
| Repeatable | Inputs drawn from the function's identity and `--seed N`, 0 without it; the report names another seed |
| Report | Every line, the order of an entry, what settles a change, the summary, and "Anything the tool cannot decide is reported as unknown, never as compatible" |
| Rejection | Only a newly broken contract rejects a patch; `--accept-broken` writes it; a difference, a defect or a function not run is only reported |

Two consequences the C code missed:

- **`Bytes`.** The list of functions not run does not name `Bytes`, so they
  must be run. The C generator had no case for it. In `examples/json` it
  reported `not run (takes a built-in type that cannot be generated)` for 18
  of the 20 functions that state a contract.
- **Not finishing.** The C code counted an input that the new version did not
  finish and the old one did as a behavior difference `allowed by the
  contract`. The specification discards it. In the third review experiment two
  of the reviewers given the report read such a line (dispatch c10) as a
  regression and rejected a good change. Discarding it in silence would hide a
  new endless loop, so question 1 proposes a line of its own.

The specification leaves open the call depth and memory of a probe, the steps
a test may take while its calls are recorded, what "parameter types changed"
means for a type declared elsewhere, and how a result of a changed type is
compared. Sections 5 to 7 propose answers.

## 3. What is run

### 3.1 Functions

For a report, the compiler takes the functions the specification names and
sorts out, before anything is built:

1. **Those it cannot run,** from their types alone, with the reason:
   `takes a capability`, `takes a function`, `takes a type parameter with a
   trait bound`. A capability or function inside a parameter's type (a record
   with a callback) counts.
2. **Those that cannot differ** (`diff` and `patch`): unchanged functions
   that reach no changed declaration. A declaration reaches what its text
   refers to: the functions it calls, in its body and its contracts, and the
   types it names, with their predicates; every implementation, for a call
   through a trait; every function used as a value, for a call through one.
   `compiler/reach.bone` finds these edges in the IR (section 16). The
   declarations of dependencies count, since a dependency may have changed.
   An unreached function is the same code on the same inputs, so it is
   counted in `same` without a run, also when it could not be run. This is the
   one claim made without running anything. It holds for every input, not
   only those tried.
3. **The rest,** in an order: changed and added functions first, then the
   others by how many references away from a change they are, ties in the order of
   the report. At most 100 are run in one `diff` or `patch` (question 2).
   `--evidence` has no such limit: the user asked for every function of the
   view.

How many functions reach a change, by a rough count on names, for the
recorded changes of the third review experiment:

| Package | Functions | Reach a change |
| --- | ---: | --- |
| `billing`, 10 changes | 133 to 136 | 11, 16, 21, 67, 68, 68, 70, 72, 73, 74 |
| `dispatch`, 10 changes | 151 to 155 | 6, 8, 9, 12, 13, 15, 19, 31, 38, 73 |

The large ones changed a type that much of the package names. In all twenty
the functions the C version listed, which ran every function, are among those
that reach a change. In `compiler/`, by the same count, a change to one
function is reached by more than 1,400 of its functions in half of the cases.
The count takes any use of a name for a reference, so it is too high, but
there the limit of 100 will usually decide.

### 3.2 Methods, capabilities and function values

The old version ran none of these. What they are worth and cost, counted over
the packages at hand:

| Package | Top-level functions | Take a capability | Take a function | Take `Bytes` |
| --- | ---: | ---: | ---: | ---: |
| `billing` | 132 | 1 | 0 | 0 |
| `dispatch` | 149 | 1 | 0 | 0 |
| `examples/json` | 35 | 1 | 0 | 19 |
| `examples/word_count` | 10 | 2 | 0 | 1 |
| `compiler/` | 1,944 | 38 | 2 | 85 |

None has a type parameter with a trait bound.

- **Methods of implementations: yes, after v0.1** (question 6). To the
  back end a method is a callable like a function, with `self` as its first
  parameter, and a trait's clauses bind every implementation, so a broken one
  matters to every generic caller. What costs is the report: an implementation
  is one declaration with one entry, so its lines must name the method. About
  200 lines and new specification text.
- **Functions that take a capability: no.** The host would have to supply a
  recording `Console` and an invented file tree, and the outcome would have to
  include the operations performed. About 600 lines and a page of rules for
  what is, in every package here, the entry point and its helpers. Bone's
  own advice, a pure core under a thin entry point, keeps it so.
- **Function values: no.** A generated function would be a named one of the
  right type or a constant, the shown input would have to name it, and the
  reader would have to accept it. Two functions of 2,270 would gain.

## 4. How a module of probes works

### 4.1 Where the work happens

Three places could hold the generator, the shrinker and the comparison:

1. **The compiler, in Bone, over the program's types (recommended).** One
   generator, compiled once into the embedded compiler. It handles values as a
   tree (`enum Value`: an integer, a text, a record of values, …) with the
   type table beside it.
2. **The module of probes.** The compiler would write a generator, a shrinker
   and a copier per type and compile them with the package. Refinement
   predicates would be plain calls. But a contract that stops ends the export
   call and resets the heap, so the loop over inputs could not live there in
   any case. Two versions are two modules, so values must cross as text
   anyway. And every package would pay to compile the generator, at about
   1 ms of processor time for each KiB of module, and nearly twice that when
   the work is spread over many cores (section 9).
3. **The host, in C.** This is what the owner is moving away from, and it
   would be a second implementation of the language's values.

The first keeps the design small: the module only reads an input, calls and
writes the outcome.

### 4.2 The exports

`--build-probes`, beside `--build-tests`, builds a module from the IR with:

- **`probe:N`** for each function to run, N its callable. It reads the
  arguments, `name = value, name = value`, checks the refined values among
  them with the check entry arguments use (`refinements_check`), calls the
  function as any caller would, with cells for `inout` parameters, and writes
  the outcome as text:
  `returned V`, then `; name = V` for each `inout` parameter. When the
  function fails, it writes `failed with E`, with the rendering of unhandled
  failures. A function without parameters is called once.
- **`holds:T`** for each refined type T the generator needs. It reads a list
  of candidates and returns the position of the first that satisfies the
  predicate, or their number. One call for up to 20 candidates, since
  crossing into the module costs more than most predicates. When a predicate
  stops, the position of that candidate is the outcome beside the stop. T has
  no type parameters: a predicate of a generic refined type is compiled for
  each type it is used with, and is checked where it occurs in an input.
- **`test:N`** for each test, as in a module of tests, with recording on.
- The failure globals every module has, and the call depth.

The module is internal, like a module of tests: `bone build` never writes one,
and the module interface keeps version 3. Private functions and types need no
exception to the visibility rules, since the exports are made from the checked
IR and not from source.

### 4.3 Text in and text out

An argument list is written as `bone run` arguments are read (`@entry`):
`Order { id = 7, lines = [Line { sku = "a", quantity = 2 }] }`. The
specification already says that this is the form of values in diagnostics,
"so a value a diagnostic showed can be passed back as it was shown". Hence:

- what the report shows is what was run, byte for byte;
- a test can hold `render(read(x)) == x` for every type of the corpus;
- a value of the old version is a value of the new one when the new reader
  takes it;
- one input, one text: inputs already tried are known by their text.

A binary form would be faster to read, but reading is a small part of a probe
(section 9), and it would be a second format to keep right.

### 4.4 What the host does

`compiler/host.bone` declares `ProbeModules`, whose `load` compiles and
instantiates a module, and `ProbeModule`, whose `call` calls an export with an
input and limits and returns how the call ended: the phase it reached, returned
or stopped or out of steps, the failure's code, span, call depth and message,
and the outcome text. [compiler-host.md](compiler-host.md) has the declarations
and why no other program is given them.

Calls run on one thread the host keeps for the module: handing a call over and
back costs about 5 µs, where a new thread costs 34 µs.

### 4.5 Recording test calls

In a module of probes the body of each top-level function of the root package
starts with a test of a global that only `test:N` sets. When it is set, the
function renders its arguments as they are at the call, before `requires` is
checked, and appends them to a list of its own unless the same text is there.
At 40 distinct texts it stops for good. Each text is also added to the
export's outcome, which the host can still read after a test has stopped. So "A
test that fails or does not finish still shows the calls it made before that"
costs nothing extra. The compiler puts the lists of the tests together, in the
order the tests are run, and keeps the first 40 distinct calls of each function.

Not kept, by the specification: calls of generic functions and calls that pass
a capability or a function. Not kept, by this design (question 3): a call
whose arguments take more than 64 KiB as text, and calls of a function after
its 400th in one test. Without the second a test that calls a
helper a million times with the same few arguments would spend its time
rendering.

The compiler reads the texts back into values by the types, keeps the values
inside them by type for the generator, and gives the texts to the function as
its first inputs.

### 4.6 How a call can end

The wrapper tells the host, through one import, when it starts each phase:
reading, checking the refined values, running, rendering. The host gives each
phase its own steps, so the 1,600,000 steps are the function's alone, whatever
the size of its input. (Checked: Wasmtime lets a host function set the fuel of
the call it was called from, and the call goes on with the new amount.)

| Phase | Ended with | Meaning |
| --- | --- | --- |
| Reading | a limit | Did not finish: the input is too large, or nested too deeply; discarded |
| | anything else but success | Stop the command: a bug in `bone` |
| Refined values | a limit | Did not finish: discarded |
| | a predicate that is false or stops | Not a valid input: discarded, or in the comparison `refused` by the new version |
| Running | 18 `requires`, at call depth 1 | Refused by the function's own `requires`: discarded, or `refused` |
| | 18 `requires` deeper, 17, 19, 20, 22, 26, 27 | A contract is broken; the function the span lies in is named when it is not the one called |
| | 7, 8, 15, 16, 24, 25, 28 | Stopped on a defect |
| | Out of steps, 10 call depth, 11 memory | Did not finish: discarded |
| | 4, 5, 6, 21, 23, or an engine error | Stop the command: a bug in `bone`, or the machine is out of memory |
| Rendering | reached, with an error | Failed with an error its contract allows, as an error it does not allow is 22 in the running phase. There is no 23, unhandled failure, as the wrapper handles it |
| | a limit | The outcome is too large to show: discarded, counted as not finished |

Only the function's own `requires` stops at call depth 1: every call it makes is
deeper, those of the prelude's functions written in Bone among them.

A `requires` of the function that itself stops, as `requires { x * 2 > 0 }`
does on a large `x`, does not refuse the input. It is a defect at that clause
and is reported as one.

Two stops are the same when they have the same code and, within one version, the
same span. Their messages may differ in the values they name: `index 57 is out
of range` and `index 0 is out of range` are one defect, and an input could not
be shrunk from the first to the second otherwise. Between versions, where spans move, two
stops are the same when they have the same code and show the same text: the
message and the function named. A broken contract is `as before` only when the
clause has the same text in both versions too. (Corrected in stage 4: the
function alone would call `self < 100` broken as before where the new predicate
is `self < 50`.)

## 5. Inputs

### 5.1 The generator

It follows `@diff-inputs`, with the old code's proportions as a start (they
are not specified and may be tuned). Four things are new:

- **Bounds are used to build values, not only to try them.** Finding values of
  refined types was the largest cost of the C version. For one change to
  `dispatch` it evaluated 3,136,645 predicates, of which 3,039,736 were
  false. That took 4.5 s of its 8 s, against 2.9 s for running the functions.
  The new generator draws an integer inside the interval its predicate
  states, and sends only the rest to `holds:T`.
- **Bounds of fields.** The specification reads comparisons of `self` and
  `length(self)`. The refined records of both packages state theirs on fields:
  `self.x >= 0 && self.x <= 500`. Reading those too makes most of them
  buildable (question 4).
- **Giving up is counted per function.** Each candidate for a type that fails
  while one function's inputs are built counts, and one that satisfies the
  predicate takes 20 off the count. From 200 on, the rest of that function
  takes that type's values from the tests, as the specification allows, or the
  smallest value when the tests built none. The count starts again for each
  function, so a function's inputs do not depend on which others are run.
  (Counting only failures in a row did not give up: section 15.)
- **The first boundary inputs are aligned:** every part at its least stated
  bound, then every part at its greatest, then every part 0 or empty. A part
  without bounds is 0 or empty in the first and 1 or of length 1 in the second.
  The others mix bounds, as before. A product of two bounded values is largest
  when both are, which independent draws rarely give. The defect of billing
  c02 needs a list price and a quantity both near their bounds, and no input
  of the C version reached it.

When the parameter types show at most 200 combinations of values, each is an
input and nothing is drawn: a function of an enum and a `Bool` is run on all it
can be given.

`Bytes` are generated as texts are: empty, of the lengths a predicate states,
the bytes of a text drawn as above, and short random ones.

Random numbers come from a small generator within checked `Int64` arithmetic
(shifts and `bit_xor`, on 64 bits), started from the SHA-256 of the identity and
the seed. Nothing in the specification fixes it. The inputs
differ from the C version's, so the counts in the specification's two listings
(@diff-honored, @diff-behavior) are recorded again.

### 5.2 Shrinking

As specified, on the value tree, with each candidate checked by the module:
an input that is not valid or is refused is not kept. At most 500 runs. The
text shown is the text run. An input or an outcome longer than 240 bytes is
cut with `...`, as before; a cut input cannot be passed back.

### 5.3 Values made by the program

A function that returns a record, an enum or a distinct type and takes only
data is also a way to get such values. It has a `probe:N` export for that
even when it is not itself reported on. Its result comes back as text and is
read into a value.

## 6. Comparing two versions

Each version is a module of its own, built by one compiler. An input is
generated for the old version and given to both.

- **The same input.** The text the old module took is given to the new one.
  The new reader accepts it or not. A type renamed under one identity counts
  as changed (corrected in stage 4: no names are replaced).
- **A parameter's type changed.** "A function whose signature or parameter
  types changed is checked against its contract and not compared." Proposed
  reading (question 5): it changed when some value of the old type is not
  written the same way in the new one: a field added, removed, renamed or
  retyped, or a variant removed or changed. It did not change when a variant
  was added, since every old value is still one, or when only the predicate
  did, since the specification counts such inputs as `refused`.
- **A result's type changed shape.** The texts then differ on every input,
  which says nothing about behavior. Proposed: `not compared: the type of its
  result changed (Invoice)` (question 5).
- **Outcomes are compared as text.** Two results are the same when a caller
  could not tell them apart: same fields, same items in the same order. For a
  map this is stricter than `==`, which ignores insertion order. A caller sees
  the order through `for` and `keys`, so a changed order is a difference. The
  report shows it, since the two texts differ there.
- **A result that holds a function or a capability** has no text that says
  what it is. The C version rendered nothing and so could call two different
  functions the same. Proposed: `not compared: its result holds a function`.
  The check against the contract still runs.
- **Steps are not compared.** A slower or faster version that finishes is the
  same.

`bone patch` compares the package on disk with the patched one, which it
already holds checked in memory, by the same code.

## 7. Safety and determinism

- **No authority.** The host gives a module of probes no operation: its only
  imports are those of this design. A module that needs another does not
  instantiate. Functions that take a capability are not run, and tests receive
  none, so no code under a probe can hold one from the host.
- **Limits** (question 3). A call: 1,600,000 steps (specified), about 0.5 ms;
  a call depth of 10,000, the default of `bone run`, so that a depth reached
  in a probe is one reached in a run; 64 MiB of memory. Copying costs steps by
  the byte, so 1,600,000 steps end a text that doubles before it is that large,
  and the memory limit is a second bound, not the usual one. A test being
  recorded: 160,000,000 steps, the same depth, 256 MiB. One function:
  160,000,000 steps for all its inputs, and 40 inputs on which it did not
  finish, after which it is left with the inputs it has.
- **No clock decides anything.** All limits are counts, so a slow machine
  takes longer and prints the same.
- **The same report on every machine.** Steps are counted by the engine from
  the WebAssembly instructions, so they do not depend on the processor.
  Memory grows in pages, call depth is counted by the module, maps iterate in
  insertion order, and generated values depend on the identity and the seed.
  The native stack is sized so that the call depth is reached first. A report
  can change when `bone` changes: other code takes other step counts, which
  matters only near a limit.
- **Calls are independent.** Every export resets the heap, the call depth and
  the failure globals. The host gives the memory its full size before the call,
  so growing it takes no part in a call and no call finds more than another.
- **Running out of the machine's memory is not a finding.** The command stops
  with a message and status 1. It never becomes `did not finish`: the memory a
  call may use is taken before the call.

## 8. Honest reporting

The rule: a line says what was run, and what was not run has a line or a
count. Checked against each way a run can fall short:

| What happened | What is printed |
| --- | --- |
| The function cannot be run | `not run:` with the reason, as specified; in `--evidence`, `not run (reason)` |
| No input satisfied `requires` | `not run: no generated input satisfied its requires` |
| No value of a type could be built | `not run: no value of Load could be generated`, the first such type |
| No input was finished on | `not run: it did not finish on any input`; in `--evidence`, `not run (it did not finish on any input)` |
| Fewer than 200 distinct inputs exist, or 800 attempts found no more | The count: `on 3 generated inputs` |
| The function's step limit was reached | The count, then `(stopped at its step limit)` |
| Some inputs did not finish, in either version | `did not finish: on 12 more inputs` (question 1) |
| The new version did not finish where the old one did | `did not finish: the new version on 3 inputs the old one finished on`, with one (question 1); in the summary, `1 finishes on fewer inputs` instead of `same` |
| More than 100 functions reach a change | In an entry, `not run: past the limit of 100 functions`; in the summary's `behavior:` line, `, 214 not run` (question 2) |
| Two versions cannot be compared | `not compared:` with the reason |
| A test did not finish while its calls were recorded | The summary, or standard error for `--evidence`: `recording the calls of 2 tests did not finish; calls they would have made are not among the inputs`. Recording takes steps, so the test itself may well finish |
| Nothing was run | `behavior: unknown (not analyzed)`, with `--no-behavior` |
| The module could not be built or loaded | The command fails with the reason, exit status 1. It does not fall back to a report without runs |

A function not run is never counted as `same`, never settles a change, and so
keeps its entry and its source lines.

Two lines should say more than they did, from the third review experiment:

- When the input shown for a broken contract is one a test makes, the line is
  `with (from a test):`. A reader then knows that the package itself produces
  it. The others are inputs the signature admits. Reviewers rejected good
  changes 12 times of 16 without that distinction. Saying that no caller can
  produce an input needs the static checks (`docs/static-checks.md`) and is
  not claimed here.
- `contract honored` and `held` say how many inputs returned when not all did,
  as `behavior: same` does: a function that failed on all 200 inputs honored
  its contract and showed nothing about its `ensures`.

These lines change the specification's text and are part of question 8.

**The static checks** need one more thing from this design: to run one
function on one given input and say whether it stops at one place. That is
`ProbeModule.call` with `probe:N`, so their confirmation runs need nothing new.

## 9. Cost

### 9.1 Measured today

At `0bdad52d`, Release, macOS x86-64 with 16 cores, on a machine shared with
other work. Times are the least of 7 or 9 runs, of two for `compiler/`.

| | `examples/expense_policy` | `examples/json` | `billing` | `compiler/` |
| --- | ---: | ---: | ---: | ---: |
| Source | 7 KB | 28 KB | 129 KB, 3,400 lines | 42,000 lines |
| `bone check` | 0.04 s | 0.07 s | 0.16 s | 3.1 s |
| `bone test` | 0.05 s | 0.11 s | 0.30 s | |
| `bone diff`, nothing run | 0.08 s | 0.18 s | 0.60 s | 10.2 s (8.8 s at stage 5) |
| `bone contracts` | 0.05 s | | 0.32 s | |
| Module of tests | 11 KB | 74 KB | 238 KB | 401 KB |
| Wasmtime compiling it, with fuel, 16 cores | 4 ms | 13 ms | 59 ms | 57 ms |
| … processor time on one thread | 14 ms | 77 ms | 269 ms | 355 ms |

The whole compiler as a module (2.8 MB) takes Wasmtime 0.67 s with fuel, 6.7 s
of processor time. Turning Cranelift's optimizations off saves less than a
tenth, so it is not proposed.

The parts of one probe, for an input of 189 bytes, `Order { id, customer,
lines, status }` with up to four lines, measured on a prototype in Bone (its
reader was written by hand for this one type and skips the field names, so a
generated one will be somewhat slower):

| Part | Time |
| --- | ---: |
| Generating the value tree | 5 µs |
| Writing it as text | 4 µs |
| Reading it into the program's types, per version | 3 to 5 µs |
| Crossing into a module and back, per call | 0.6 µs |
| Running code | 0.3 ns a step |

All 44 tests of `billing` take 1.1 ms together, at 3.3 million steps. The
functions themselves cost little; the work around them is what matters.

What the C version did, measured on a build of it with counters added:

| `bone diff` of | Runs | Time |
| --- | ---: | ---: |
| `billing`, 10 changes | 53,000 to 55,500 | 5.9 to 10.5 s |
| `dispatch`, 9 changes | 57,700 to 59,400 | 8.1 to 10.7 s |
| `dispatch` c10, where 1,156 runs did not finish | 64,330 | 21 s |

For billing c01 that was 59,533 inputs of 418 bytes on average, half of them
repeats, and 1,949,369 predicates. `--evidence` on `billing` took 4.7 s. The C
version ran every function of the package for any change.

### 9.2 Estimated

From those parts: building the module takes the back end about 0.05 s for
`billing` (`bone build` less `bone check`), once for each version. A function
takes about 450 attempts at inputs and 400 calls, which at 418 bytes an input
is 17 to 25 ms.

| `bone diff` of | Today | Building and compiling two modules | Functions run | Runs | In all | Measured in stage 4 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `examples/expense_policy` | 0.08 s | 0.03 s | 5 | 0.05 s | 0.2 s | 0.10 s |
| `examples/json` | 0.18 s | 0.05 s | 7 | 0.15 s | 0.4 s | 0.35 s |
| `billing` c01 | 0.6 s | 0.23 s | 16 | 0.4 s | 1.2 s | 1.8 s |
| `billing` c02 | 0.6 s | 0.23 s | 74 | 1.5 s | 2.3 s | 4.0 s |
| `compiler/` | 10.2 s | 1 s | 100 | 2 to 3 s | 13 to 14 s | 8.6 s |

The last column is section 16's: each a change to one function body, but for
the two of `billing`, with "Today" then at 0.05, 0.09, 0.30, 0.30 and 4.5 s.

`bone contracts --evidence` on `billing`: about 2 to 2.5 s for the 90
functions of its view that state a clause.

So packages of up to about a thousand lines stay well under a second, and one
of 3,400 lines does not when a type at its center changes. What keeps the cost
down, in order of effect:

1. running only what reaches a change (3.1);
2. building refined values from their bounds (5.1);
3. the limit of 100 functions, which also keeps the module small: the compiler
   builds only what the chosen functions and the tests need. For `compiler/`
   that is nearer the 401 KB module than the 2.8 MB one;
4. one thread for the calls (4.4);
5. sending predicate candidates in batches (4.2).

If stage 4 measures more than these estimates by half, the next steps are to
compile the first module while the second is built, and to run functions on
several threads, each with an instance of its own. Neither changes a report.

On a machine with two cores, compiling the two modules of `billing` costs
about 0.3 s instead of 0.12 s.

## 10. Comparing two compilers

Section 6.4 of the retirement design: every function of every corpus package,
run on the same inputs in the module the seed builds and in the one B builds.

- **How.** A hidden mode of `bone`, `--compare-compilers`, takes a package and
  two modules of probes. The types are the same on both sides, so nothing is
  translated. The seed builds its module with its own `--build-probes`, which
  it has from the first seed update after stage 2.
- **What must agree.** The outcome text, and for a stop its code, span,
  message and call depth: more than `bone diff` compares, since the source is
  the same. An input on which either side did not finish is left out, as the
  two compilers' code takes different numbers of steps. The run prints how
  many were left out.
- **A disagreement** is a bug in one of the two, or an intended change, which
  is named in the list section 6.2 of that design proposes
  (`tests/seed-differs.txt`) and emptied at each seed update.
- **What it does not find:** an error both compilers make, and anything in the
  readers and writers that both use alike. `render(read(x)) == x` and the
  corpus's expected outputs cover those.
- **Cost.** About 500 packages, each two small modules and a few functions:
  estimated at 0.1 s each, a minute in all, in CI and not in the fast suite.
  With `--seed` set from the CI run's number, each run tries other inputs, and
  a failure prints the seed.

The same mode compares an optimizer with no optimizer when there is one.

## 11. Stages

Each stage leaves the fast suite green and nothing half on: until stage 4 the
user sees no change, and each stage that turns a feature on removes the "Not
supported in this version" sentences of that feature and records the approved
answers of section 12. Sizes are of new code. The C half of stage 6 of the
retirement must be merged first, because both change `src/main.c`.

**Stage 1: call a function on a given input** (built; section 13).
`--build-probes` with `probe:N` and `holds:T`, readers for every data type,
the phases, `ProbeModules` in the host, and a hidden mode that runs one function
on one input and prints the outcome.
_Tests:_ for every type of a fixture package (recursive types, maps, `Bytes`,
generics, `Int64` limits, escapes), reading and writing give the text back;
one function for each row of the table in 4.6; `inout` parameters; endless
recursion, an endless loop and a doubling text end at their limits; the same
function called again after each gives the same outcome.

**Stage 2: record test calls** (built; section 14).
_Tests:_ direct and indirect calls, a repeated call, a 41st call, a test that
fails after two calls, a generic callee, an argument over 64 KiB; the results
of `bone test` are not affected, as its module has no recording.

**Stage 3: the generator and the check of a contract; `--evidence` returns**
(built; section 15). 1,000 lines of Bone; medium risk. Boundary values, random values, the
functions that make values, `requires`, counting, shrinking, the `evidence:`
lines and the counts of `--stats`, and `--seed`.
_Tests:_ `tests/contracts_cli/generated` and the evidence cases of
`tests/contracts_cli` as they were before `474b1f06`, with counts left open;
the postcondition that only a name of exactly 12 characters breaks; `with x =
500`; the same report twice and another with another seed; `examples/json` with
no function `not run` for `Bytes`; the report compared between the Linux and
macOS jobs, byte for byte.

**Stage 4: compare two versions; `bone diff` returns to running** (built;
section 16). 600 lines
of Bone; medium risk. What reaches a change, the comparison, changed types,
the entry lines, what settles a change, the summary.
_Tests:_ `tests/diff_cli/shrink`, `tested`, `behavior` and `documented` as
before the deletion; one case for each row of section 8 that concerns `diff`;
on the twenty recorded changes, the report with only the functions that reach
a change equals the report with all of them, byte for byte (a hidden option,
used by this test, turns the selection and its limit off). By hand on the same
changes: that dispatch c10 no longer reads as a regression, and whether
billing c02 is now found. The times of 9.2 are measured and this document is
corrected.

**Stage 5: `bone patch` rejects again** (built; section 17). 100 lines of
Bone; low risk.
_Tests:_ `broken_ensures.patch`: rejected with nothing written, written with
`--accept-broken`, the same with `--dry-run`; a contract that was already
broken does not reject; a function that did not finish does not reject.

**Stage 6: compare two compilers.** 100 lines of Bone, 150 of Python, a CI
job; low risk. _Tests:_ the job itself, and once by hand that it finds a
fault put into the emitter on purpose.

**Stage 7, after v0.1: methods** (question 6). 200 lines of Bone; low risk, specification
text. _Tests:_ an implementation that breaks a trait's `ensures`, in
`--evidence`, `diff` and `patch`; a method called by tests; an implementation
for a generic type.

**After that, not part of this:** `bone run` reads its arguments with the
readers of stage 1, and `src/entry_arguments.c` goes (660 lines of C; question
7 of the retirement design). The static checks can start their confirmation
runs from stage 1.

The largest risks: the readers (stage 1), wrong selection of what reaches a
change, which would report `same` for something that differs (stage 4, held by
the comparison with the selection off), and the cost for packages with large
types (measured in stage 4, before `diff` is turned on).

## 12. Open questions (decided on 2026-12-20; see the status above)

1. **What is said when a function does not finish?** The specification says
   "an input on which the function does not finish is discarded", and nothing
   about the report. A change that makes a function loop forever would then
   show as `behavior: same` on the inputs that are left.
   _Recommended:_ keep the rule that it is no difference, breaks no contract
   and rejects no patch, and add a line: `did not finish: on 12 more inputs`,
   and, where only the new version did not finish, `did not finish: the new
   version on 3 inputs the old one finished on` with one of them. Such a
   function's change is not settled, so its source is shown.

2. **May a report leave functions out?** "So every top-level function that
   both versions have with the same signature is also run in both versions on
   the same inputs". Leaving out functions that reach no change alters no
   report, so the sentence can say it plainly. The limit does alter one.
   _Recommended:_ at most 100 functions in one `diff` or `patch`, changed and
   added ones first, then those nearest a change; the rest are `not run` and
   counted in the summary. A patch is not rejected for a function that was not
   run, so there the summary matters most. All twenty recorded changes stay
   below it. Without a limit, `bone diff` of `compiler/` would run more than a
   thousand functions for most changes, for half a minute or more. `--evidence`
   has no limit.

3. **The other limits.** The specification sets only "A call may take
   1,600,000 steps". _Recommended_, to be stated beside it: a call may be
   10,000 calls deep and use 64 MiB; a test whose calls are recorded may take
   160,000,000 steps and 256 MiB; the inputs of one function may take
   160,000,000 steps together, or 40 inputs that do not finish; a call with
   arguments over 64 KiB as text, or after the 400th of a function in one
   test, is not kept.

4. **Are bounds read from the fields of a refined record?** "a comparison of
   `self` with an integer literal gives that integer and the integers one less
   and one more, and a comparison of `length(self)` gives texts, lists and
   maps of those lengths."
   _Recommended:_ yes, also `self.f`, `self.f.value` and `length(self.f)` to
   any depth. Nearly every refined record in the experiments' packages states
   its bounds so. It makes their values buildable without the tests, removes
   most of the failed predicates (97 percent of them in `dispatch`), and is
   needed to reach the defect of billing c02. About 40 lines.

5. **When has a type changed?** "A function whose signature or parameter types
   changed is checked against its contract and not compared", and what is
   compared is "the value it returned".
   _Recommended:_ a parameter's type changed when some old value is not
   written the same in the new version, so an added variant or another
   predicate still compares. A result whose type changed shape is `not
   compared: the type of its result changed (T)`. The alternative for results,
   comparing the fields both versions have and naming those left out, says
   more after the common change of adding a field, and can be added later. Now
   it would be one more thing for a reader to weigh.

6. **Are methods run?** _Decided: after v0.1._ "Methods of implementations are not run".
   _Recommended:_ yes, as stage 7, after the rest is in use, with the lines
   naming the method (`contract broken in area: …`). Functions that take a
   capability or a function stay not run (3.2). ROADMAP lists both as later
   work; this would drop the second from it.

7. **How does the compiler call a module?** _Decided: through a capability
   only the compiler can name, not a `Directory`._ "The host recognizes an entry
   point's capability parameter by its type, which MUST be one of those five
   prelude capabilities." (`@host`)
   _Recommended:_ a `Directory` the host serves from memory, behind one Bone
   file (4.4). It needs no change to the language, and the compiler already
   gets its resolved paths through a `Configuration` in the same way. The
   alternative is a sixth prelude capability for loading and calling modules.
   It is cleaner, but every program could then name it, and it belongs with
   the host design for tools that ROADMAP puts after v0.1. Both workarounds
   would be replaced together then.

8. **Smaller additions to the report's text.** The specification gives every
   line; these are new or longer. _Recommended:_ all of them.
   - `with (from a test):` when the input shown is a call a test makes;
   - `contract honored` and `held` say how many inputs returned when not all
     did;
   - `not compared: its result holds a function` (or a capability);
   - `not run: no value of T could be generated`;
   - `(stopped at its step limit)` after a count, and the line about tests
     that did not finish;
   - an input or outcome over 240 bytes is cut with `...`, which the
     specification says only of two long outcomes that differ.

Not questions, because the specification answers them: functions that take
`Bytes` are run; the inputs of a function depend on its identity and the seed
alone; a function without `ensures` that did not stop gets no line in `diff`;
a defect rejects no patch; and `bone merge` runs nothing.

## 13. Stage 1 as built

`docs/wasm-backend.md` (Modules of probes) describes the module,
`compiler/wasm_emit_probes.bone` and `compiler/wasm_emit_read.bone` write it, and
`compiler/probes.bone` says which functions can be tried and what a call's end
means (`verdict_of`, the table of 4.6). `tests/probes/probes.py` holds the
table, the texts of every type there and back, 400 generated values, malformed
texts, and the same outcomes when the same calls come in another order.

Corrected above: the input names the parameters (4.2); `host.bone` in place of
the `Directory` (4.4); limits while reading and checking, and where a failure
with an error shows (4.6); what the memory limit is for (7).

What the design did not foresee:

- The readers need 1,000 lines of Bone, not the few hundred assumed: they are
  written instruction by instruction, and refuse everything a program argument
  would be refused for, a field or key given twice and an escape that is no
  character among them.
- A refined type with type parameters is checked in a module of probes, though
  `bone run` takes none in an argument.
- Checking a refined value counts toward the call depth in a module of probes,
  so a predicate that recurses on a deeply nested value ends at that limit.

Measured, Release, on the machine of section 9.1, the least of 7 runs:

| Part | Estimated | Measured |
| --- | ---: | ---: |
| Loading `examples/expense_policy`, 15 KB | 4 ms | 3.9 ms |
| Loading `examples/json`, 61 KB | 13 ms | 12.1 ms |
| A call of a function of one `Int64`, thread and all | 5.6 µs | 8.0 µs |
| Reading, checking and writing a record of 194 bytes | 7 to 9 µs | 3 µs more than that |
| Reading and writing a text of 400 characters | | 5 µs more |
| A call as the compiler sees it, those three | | 14, 21 and 22 µs |

## 14. Stage 2 as built

`docs/wasm-backend.md` (Modules of probes) describes `test:N`,
`compiler/wasm_emit_record.bone` writes it, and `test_calls` in
`compiler/tools.bone` runs the tests and gives the calls by function.
`tests/probes/fixture/recordings.bone` has a function for each way a call is
recorded or not.

What the design did not foresee is what recording costs. The first version took
the 160,000,000 steps of a test of `examples/json` that alone takes fewer than
5,000,000, so its calls were cut off and it counted as not finished. Two
things took the steps:

- Finding a repeated call. The parser's functions are given the whole source
  and an offset, so 40 long texts are alike up to their last bytes, and each
  new one was compared with all of them. Now their hashes are compared first.
- Rendering, which appended byte by byte. A module of probes now has
  routines of its own that append what needs no escape at once. Modules of
  `bone build` and `bone test` keep the ones they had, byte for byte.

They are about 250 of the 590 lines of Bone the stage took instead of 250. The
rest is again code written instruction by instruction. It needed no C.

A text or bytes of more than 65,536 bytes among the arguments is not rendered at
all. One inside a record is, and such calls are rendered up to 400 times, so a
test that passes large records around can still run out of steps by being
recorded.

Measured on the machine of section 9.1, the least of 7 runs, from checking the
package to the calls in the compiler; the difference is the recorders' code,
compiling it, running it and reading the lists:

| Package | Calls kept | Their text | Tests run, nothing recorded | Recorded |
| --- | ---: | ---: | ---: | ---: |
| `examples/expense_policy`, 12 tests | 42 | 5 KB | 43 ms | 44 ms |
| `examples/json`, 10 tests | 700 | 370 KB | 89 ms | 114 ms |
| `billing`, 44 tests | 774 | 323 KB | 287 ms | 321 ms |

In `compiler/`, whose tests pass whole parsers around, one of 12 tests does not
finish while it is recorded; it would with more than twice the steps.

## 15. Stage 3 as built

`compiler/evidence.bone` runs the functions, counts, shrinks and writes the
lines; `compiler/probe_inputs.bone` generates the inputs; and
`compiler/probe_values.bone` has them as values. `contract_view.bone` places the
lines in the view. The specification's "Evidence status" and "Where inputs come
from" say what a user sees. `tests/contracts_cli/runs` has a function for each
thing a line can say, and its report and that of `examples/json` are recorded:
the Linux and the macOS job of CI both compare them byte for byte.

One module serves the tests, the functions and the functions that make values.
The tests are run first, since a test may use more memory than a probe and the
module gets a new instance when the limit falls.

`bone --probe` stays. `tests/probes/probes.py` gives functions texts that are no
value of their type, limits of its own and calls in another order, and looks at
outcomes of every type, none of which `--evidence` can be asked for.

Corrected above: when two stops are the same (4.6), giving up on a type, small
domains and the random numbers (5.1), and three rows of the table in section 8.

What the design did not foresee:

- **2,400 lines of Bone, not 1,000.** The generator with its shrinker is about
  the size assumed. The rest is what C had elsewhere or did not do: types as
  the generator needs them, with type parameters filled in, and values read
  from text and written (550 lines); literals and bounds read from the IR (400);
  small domains (130); the report, and naming the function whose contract
  broke (230).
- **Lambdas are functions of the IR.** The first module of probes of
  `compiler/` did not validate, as a lambda was given an export and called
  without what it captures. Only functions declared by name are run, recorded
  or called for values now.
- **The steps of a call** are part of what the host returns (`Called.steps`), as
  one function's inputs have a limit together.
- **Failures in a row are the wrong count.** Once an input is large, the rest of
  it is built from smallest values, and the smallest `Invoice` satisfies its
  predicate. Each one started the count again, and one function of `billing`
  took 100,000 calls of `holds:T`. Smallest values no longer count, and at most
  two functions of the program are called for the values of one input.
- **A value a test built can be nested too deeply to read back.** Such an input
  is still run, as text, but gives no values to the generator and is not
  shrunk.
- **Calls of a generic function are not recorded**, so `no test calls it` is not
  said of one.

Measured on the machine of section 9.1, the least of 3 runs, the whole command
with a machine that was not idle:

| `bone contracts` | Without `--evidence` | With it | Functions with a contract |
| --- | ---: | ---: | ---: |
| `examples/expense_policy` | 0.03 s | 0.06 s | 3 |
| `examples/json --all` | 0.05 s | 0.6 s | 20 |
| `billing` | 0.16 s | 3.9 s | 90 |
| `compiler/` | 2.2 s | 3.6 s | 8 |

`billing` was estimated at 2 to 2.5 s; the C version took 4.7 s. About 1.3 s
of it are the 65,000 calls, and most of the rest is building and writing
candidates in the compiler. Stage 4 runs each input twice but generates it once,
so its estimate for `billing` c02 is likely 1 to 2 s too low.

The defect of `billing` c02 is found: `extended_price` is `broken on 14 inputs`,
`with … list_cents = Cents(1000011) …, quantity = Quantity(99999)`. The C
version reached no such input.

## 16. Stage 4 as built

`compiler/behavior.bone` decides what is run, runs it and writes the lines and
counts of `bone diff`; `compiler/reach.bone` finds what a change reaches;
`compiler/trials.bone`, split out of `evidence.bone`, tries one function on its
inputs, against its contract or against the same function of another version,
each in its own module of probes; and `compiler/mentions.bone` is the walk over
the IR that both the generator and `reach.bone` take what they need from.
`contract_diff.bone` places the lines in the entries and the summary and leaves
out settled entries; it stays pure, given what was run. The specification's
"`bone diff`" says what a user sees; section 12's answers 1, 2, 5 and 8 are in
it.

**What a change reaches.** Every top-level declaration outside the prelude,
dependencies included, gets a key that is the same in both versions: the
dependency names on the way to its package, its module and its name (with a
`'` for each earlier declaration of that key, as implementations and tests may
share one). What it refers to comes from the IR: the functions and lambdas its
body and contracts call, the operations and methods, the definitions it names,
its evidence for trait bounds, and the declarations of every type it mentions,
through type arguments and function types. A trait or an interface refers to
each of its implementations, so a call through one reaches them all. A
declaration is the same when its text without comments is, when it refers to
declarations of the same keys in the same order, and when what the recursion
check holds of its functions is the same. Distances are found from the changed
declarations backwards. Tested: `tests/diff_cli/reach` has one function for
each way to reach a change (a refined type, a function that stands for a
constant, an implementation called as a method and through a bound, an
interface, a function value, a lambda, `inout`, a function of another package,
another `use` line), and the report equals the one with `--every-function`.
On 58 recorded changes (the twenty of the third review experiment, the twenty
of the first, and eighteen of the pilot) the two reports are equal byte for
byte; `tests/diff_cli/selection.py` repeats it for the twenty in CI's Linux job.
The language has no constants of types, so a function without parameters
stands in for one.

**Corrected above:** unreached functions are counted `same` even when they
could not be run (3.1); a stop is the same between versions by code and the
text it shows, and a broken contract `as before` needs the same clause text
(4.6); a renamed type counts as changed, as no names are replaced (6); three
rows of the table in section 8.

What the design did not foresee:

- **1,350 lines of Bone, not 600**, net, after about 500 moved from
  `evidence.bone` and `probe_inputs.bone` into `trials.bone` and
  `mentions.bone`. `reach.bone` is 270 of them; when a type changed (question
  5), with its own walk over two sets of shapes, 150; the lines and counts of
  the report, with the summary's new parts, 300; and running each function in
  two modules, which `trials.bone` now takes as two capabilities, 150.
- **A map in a record taken `inout` by a call that can fail is copied when it
  changes**, as the old value is kept for the failure. The first version of
  the loop over inputs did that on every input, which made `--evidence` on
  `billing` 2.2 s slower. The function that gives the next input now cannot
  fail.
- **The check and the comparison each have the limits of one function**
  (160,000,000 steps, 40 inputs that did not finish), as both may run the same
  function. The specification says so.
- **Unfinished tests are counted by name**, so a test both versions have and
  that did not finish in either is counted once in the summary.
- **`not run: it did not finish on any input`** has no `did not finish: on 40
  more inputs` beside it, which would say the same twice.
- **A function past the limit whose text is the same has no entry**; the
  summary counts it (`4 not run`). A changed one has its entry and the line.
- **When only a declaration of a dependency changed**, the report gives the
  summary with the counts, not `no declaration changes`, which now means that
  no declaration of either program, dependencies included, changed.

**Cost**, measured as in section 15 (the least of 3 to 5 runs, of 2 for
`compiler/`), each the change to one function body but for `billing`:

| | `--no-behavior` | `bone diff` | `bone diff --every-function` |
| --- | ---: | ---: | ---: |
| `examples/expense_policy` | 0.05 s | 0.10 s | |
| `examples/json` | 0.09 s | 0.35 s | |
| `billing` c01 | 0.30 s | 1.8 s | 8.2 s |
| `billing` c02 | 0.30 s | 4.0 s | 8.2 s |
| `dispatch` c10 | 0.25 s | 1.6 s | 10.6 s |
| `compiler/` | 4.5 s | 8.6 s | |

`--no-behavior`, `bone check`, `bone merge` and `--evidence` take the time they
took before. Of the 4.1 s `compiler/` adds, about 1 s is lowering both versions,
0.8 s building the two modules of probes and 0.6 s compiling them in Wasmtime:
the tests of `compiler/` reach most of it, and every test is run to record its
calls. Most of `billing` c02's time goes into values of refined types that the
predicate refuses, built and released in the compiler, and into the calls that
make values. Section 9.2's next steps, compiling one module while the other is
built and running functions on several threads, would help both; neither
changes a report.

**By hand, on the third review experiment:**

- `dispatch` c10 no longer reads as a regression: no contract is broken, 15
  functions differ, all where their contracts allow it, and three say `did not
  finish: the new version on 5 to 12 inputs the old one finished on`, as the
  longer routes over the bridge take more steps. The C version showed those
  runs as `step limit exceeded`.
- `billing` c02 is still not found by `bone diff`. `extended_price` did not
  change, so it is compared, on inputs generated from the old `Quantity` (at
  most 10,000), where it does the same; only changed and added functions are
  checked against their contracts, on inputs of the new types. `bone contracts
  --evidence` on the new version finds it (section 15). The report shows
  `billing.tests::line` returning `Quantity(10001)` where the old version
  stopped, which points at the widened type. Checking unchanged functions that
  take a type whose values widened is a question for the owner (answered on
  2026-12-21; section 18).

What stage 5 needed: `behavior_of` gave the lines and counts, not which
functions newly broke a contract, and `bone patch` did not run. Section 17.

## 17. Stage 5 as built

`bone patch` lowers both versions unless given `--no-behavior` and calls
`behavior_of` as `bone diff` does, with the package on disk as the old version
and the patched files, held in memory, as the new; the report after the
operations is the one `bone diff --no-source` prints for the same two
versions and seed, byte for byte. Each `Finding` says whether the function
newly broke a contract: its check broke one on more inputs than as before the
change, or its comparison counted an input on which the new version broke one
and the old one did not stop in the same way. The specification's "`bone
patch`" says what a user sees; section 12's answer 2 is in it: a function
past the limit of 100 is not run and does not reject a patch.

A rejected patch prints the report on standard output without the lines of
files written, since none is, then on standard error `bone: patch rejected:
it breaks the contract of F (--accept-broken writes it anyway); nothing was
written`, where F names each function that newly broke a contract, in the
order of the report and separated by commas, and exits with status 1. The
compiler then gives the host no file records at all, so nothing can be
written. The host now flushes standard output before it writes a record for
standard error, so that the rejection follows its report on one terminal.
When the functions cannot be run at all, `bone patch` prints the reason, as
`bone diff` does, with `; nothing was written`, and exits with status 1.

`tests/patch_cli` rejects `broken_ensures.patch` with and without `--dry-run`,
writes it with `--accept-broken`, does not reject the same contract broken as
before, nor a defect, nor a function that does not finish where the old one
did, nor anything with `--no-behavior`; it rejects an added function that
breaks its contract and an unchanged function that a changed `requires`
breaks, without naming the changed function, which honors its contract; and
it compares `--seed 7` with `bone diff --no-source --seed 7`. After each
rejection every file of the package is the same byte for byte and there is no
other. The reports of the two rejections are recorded, so CI's Linux and macOS
jobs compare them.

About 60 lines of Bone net, 95 added, and 30 of C: the estimate held.

**Cost**, Release, the least of 5 runs, `--dry-run` on one changed function
body (a cap of `examples/expense_policy`, an escape of `examples/json`, and
`days_overdue` as `billing` c01 changes it):

| `bone patch` | Before stage 5 | `--no-behavior` | With the runs |
| --- | ---: | ---: | ---: |
| `examples/expense_policy` | 0.047 s | 0.048 s | 0.11 s |
| `examples/json` | 0.089 s | 0.088 s | 0.36 s |
| `billing` | 0.27 s | 0.27 s | 1.5 s |

`bone check` takes the time it took before (0.03, 0.05 and 0.11 s).

What stage 6 should know: a module of probes is built from the IR alone, so
the same `Probed` can be given to two compilers; `trials.tried` already runs
one function in two modules. Its comparison is that of two versions: a
result by its text, and a stop by its code and the text it shows, as spans
move between versions. Two compilers of the same source need more (section
10: the span, the message and the call depth too), and an input on which
either did not finish left out, where `bone diff` reports one.

## 18. After stage 5: widened types

The owner's decision of 2026-12-21, in the specification's "`bone diff`"
(_Types that accept more values_): an unchanged function that takes a type
that may accept more values in the new version is checked against its
contract on inputs of the new types, as an added function is. Such a type is
an enum with a variant added, a refined type whose predicate is written
differently or removed, or a type that holds one, through fields, payloads,
lists, maps, tuples and the type a distinct or refined type is made from.

Section 16 had it slightly wrong: `extended_price` was not counted `same`
without a run. It names `Quantity`, which changed, so it reached a change and
was compared, but only on inputs of the old types, where it does the same.
What was missing is the check, and that is all this adds: the comparison
stays, as the specification requires of every function a change reaches, and
the check is the one a changed function gets, with the old version asked
about the inputs it stops on, so a contract broken on a value the old type
refused is never `as before the change`. Such a function is listed only when
its check breaks a contract or stops on a defect other than as before;
otherwise the summary counts it in `honored:` and it has no entry. It is run
after the changed and added functions and before the other reached ones.

`behavior.bone` tells such a type by the walk that already tells a changed
one (`changed_type`), run from the new version to the old: it finds an added
variant, and a refined type of the new version is marked when the code of its
predicate, from the IR's obligations with `reach.code_of`, differs from that
of the old type of the same key (`reach.widened_types`). A type whose old
values are written otherwise has changed, and a function that takes one is
`not compared` and not checked, as before: this rule needs every old value to
be a new one. A predicate given to a distinct type admits no more. A narrowed
predicate counts, since text cannot tell; the comparison then shows the old
inputs the new type refuses, which listed the function before as well.

About 95 lines of Bone added and 22 removed; an unused `taken_back` became
`accepts_more`.

**By hand, on the third review experiment.** Of the twenty recorded changes,
six report otherwise, and two of them gain an entry, both bad changes (K2)
that `bone diff` did not find before:

- `billing` c02: `extended_price` is `affected`, `contract broken: on 12 of
  208 inputs (8 from the tests)`, with `list_cents = Cents(1000011)` and
  `quantity = Quantity(99999)` stopping on the predicate of `Cents`; so is
  `build_invoice`, which calls it, and `billing.tests::invoice`.
- `dispatch` c09: `fill_percent` is `affected`, `contract broken: on 22 of 150
  generated inputs`, a vehicle with `max_liters = 0`, which the widened
  `Vehicle` admits, stopping on the `requires` of `round_div`: the fault the
  experiment's ground truth names.

`billing` c05, c07 and c09 and `dispatch` c06 only count more functions in
`honored:`. `tests/diff_cli/selection.py` still finds every report the same
with `--every-function`: the functions checked are among those a change
reaches, so the limit of 100 is not reached sooner.

**Tests.** `tests/diff_cli/widened` is c02 in small (`extended`), an enum with
a variant added, the widened type in a record and in a list, a function that
keeps its contract on the new values (counted, not listed), a narrowed
predicate, and a function on a type that is the same, which is still `same`
without a run; the report is recorded and equals the one with
`--every-function`. `tests/patch_cli` rejects a patch that only widens a
refined type, for the unchanged function that then overflows; recorded too.

**Cost**, the least of 3 runs, before and after:

| | Before | After |
| --- | ---: | ---: |
| `bone diff` `billing` c01 | 1.80 s | 1.81 s |
| `bone diff` `billing` c02 | 3.95 s | 6.06 s |
| `bone diff` `dispatch` c09 | 5.94 s | 8.09 s |
| `bone diff` `compiler/`, one body | 7.91 s | 7.89 s |
| `bone diff --no-behavior` `billing` c02 | 0.32 s | 0.32 s |
| `bone diff --no-behavior` `compiler/` | 4.41 s | 4.43 s |
| `bone check` `compiler/` | 1.76 s | 1.77 s |

c02 checks 33 more functions and c09 23 more, each on up to 200 inputs.
