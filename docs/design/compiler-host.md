# Design: host operations for the compiler alone

Status: decided by the owner on 2026-12-21: all three recommendations of
section 8 accepted. Both parts of section 7 are built; what they found wrong in
this design is corrected in place and listed in sections 9 and 10. The owner turned down a `Directory`
served from memory on 2026-12-20 ([probes.md](probes.md), question 7) and
asked for a capability only the compiler gets. This replaces section 4.4 of
that design and the `Configuration` parameter `resolution`. The host is
described as it is after stage 6 of
[retire-c-front-end.md](retire-c-front-end.md).

## 1. Summary

- `compiler/host.bone` declares two interfaces, `PackagePaths` and
  `ProbeModules`. The host serves them to the module `bone` embeds and to
  nothing else.
- `compiler/` stays an ordinary program. Its entry point takes the prelude's
  capabilities only and gives the rest of the compiler implementations of the
  two interfaces written in Bone. A second package of one file,
  `compiler/embedded/`, has the entry point that takes them from the host.
  `bone` embeds that package's module.
- No other program can hold one from the host: `bone build` and `bone run`
  refuse its entry point (`BONE-RUN-003`), and `bone run` refuses a module
  that imports the operations.
- It is not a language change, and no seed update is needed to build it. The
  tests that embed the seed itself do need one (section 6).

**What was tried.** A prototype of the Bone side, not committed: the committed
seed built it, B = C held, and the embedded module imported the operations of
4.1. The host side was not built. Behavior "today" was run at `ccafe9a9`.

## 2. What the specification already allows

`@capabilities`: "The host provides the operations of an interface it knows:
`bone run` provides the prelude's […]; an embedding host may provide others."
`@host-failure` lets such an operation take and return records and enums, fail
with an error, and return "a capability that derives from `Self`, which the host
mints". So a package can declare a host capability today: `bone check` accepts
it and `bone test` runs. Only `bone build` and `bone run` refuse, as they are not
the host that knows it:

```text
bone: application error [BONE-RUN-003] own: the host supplies only the
capabilities Console, ErrorConsole, Configuration, ReadDirectory, Directory and
Authority
```

## 3. Options

- **A. Declared in `compiler/`, taken by a second package (recommended).**
- **B. Declared in `compiler/`, taken by its own entry point.** One package, but
  the build, `scripts/update-seed.sh` and the comparison tests run
  `compiler.wasm` with `bone run`. That would have to start an entry point the
  specification says does not start, and serve operations that only refuse.
- **C. An extra prelude, or part of one, for the compiler.** Whoever reads
  `compiler/` must know to use it. Without it `bone check compiler` fails, and so
  does `examples/lexer`, which depends on `compiler/`.
- **D. A sixth prelude capability.** The baseline the owner turned down: the
  specification would describe to every user what no program can be given.

| | A | B | C | D |
| --- | --- | --- | --- | --- |
| A user program names it | unknown name | unknown name | unknown name | accepted |
| … takes one at its entry | `BONE-RUN-003` | `BONE-RUN-003` | unknown name | refused, by a new rule |
| Specification | nothing required | exceptions in `@host`, `@wasm` | `@prelude`: "There is one prelude" goes | `@prelude`, `@host`, `@wasm` |
| Front end | none | none | loads a second prelude | none |
| Back end | a hidden build mode | an exception to `BONE-RUN-003` | host capabilities of two preludes | one more name |
| Host, beside the operations | none | refusing versions for `bone run` | as B, and the prelude | as B |
| `check`, `test` on `compiler` | as today | as today | need an option | as today |
| `bone run compiler.wasm` | as today, no probes | starts by exception; an operation stops it | as B | as B |
| Seed updates | none | one, before use | one, before use | one, before use |

## 4. The recommended option

### 4.1 The declaration

`compiler/host.bone`, in full:

```bone
module host

/// Why the host refused: a path that cannot be resolved, in the C library's
/// words, or a module it cannot load or call, in the engine's.
public record Refused { reason: Text }

// The host serves these capabilities to the module `bone` embeds
// (compiler/embedded/) and to no other program.

/// The operating system's resolution of package paths.
public capability PackagePaths {
    /// The absolute path that path resolves to, after symbolic links and
    /// with each `..` taken as the operating system takes it.
    function resolve(path: Text) -> Text
    effects { package_paths.resolve<Self>, fails<Refused> }
    requires { starts_with(path, "/") }
    ensures { starts_with(result, "/") }
}

/// A call's limits: steps for the running phase and for each other, call
/// depth, and bytes of memory.
public record CallLimits { steps: Int64, other_steps: Int64, call_depth: Int64, memory: Int64 }

/// The phases of a call, in order: the module reads the input, checks the
/// refined values in it, runs, and renders the outcome.
public enum Phase { reading, checking, running, rendering }

/// How a call ended: a runtime error's code and span as a module reports them.
public enum Ending {
    returned,
    stopped(code: Int64, start: Int64, end: Int64, call_depth: Int64, message: Text),
    out_of_steps,
}

/// What came of a call: the phase it reached, how it ended, the text the
/// module left, which is there also when the call stopped, and the steps the
/// running phase took.
public record Called { phase: Phase, ending: Ending, text: Text, steps: Int64 }

/// Runs the modules of probes the compiler builds (wasm.build_probes).
public capability ProbeModules {
    /// Compiles and instantiates a module, which is given no operation of a
    /// capability.
    function load(contents: Bytes) -> capability ProbeModule
    authority { result derives_from Self }
    effects { probe_modules.load<Self>, fails<Refused> }
}

/// A loaded module. It lasts until the compiler returns.
public capability ProbeModule {
    /// Calls the export name with input, in a reset heap. The call depth is
    /// at most what the stack of the module's thread is sized for.
    function call(name: Text, input: Text, limits: CallLimits) -> Called
    effects { probe_modules.call<Self>, fails<Refused> }
    requires {
        limits.steps > 0 && limits.other_steps > 0 && limits.memory > 0
        limits.call_depth > 0 && limits.call_depth <= 10000
    }
}
```

- **Two capabilities, not one.** Nine modules load packages, and two or three
  will run probes. One capability would let `load` run modules.
- **`load` returns a capability**, so no call can come before a load, and the old
  and the new version are two values.
- **`Refused` is a type of its own**, since recovering from a `resolve` that
  returns `Text` and `fails<Text>` is `BONE-FAIL-011`.
- **`call` fails only when the call could not be made**: no such export, an
  engine error, the machine out of memory. The command then stops
  (probes.md, 4.6). Everything a probe itself can do is an `Ending`, the call
  depth and memory limits included, as codes 10 and 11.

### 4.2 How values cross

- **Module bytes** are an ordinary `Bytes` argument. Wasmtime compiles them from
  the compiler's memory, with no copy and no file name.
- **The input** is what the module of probes gets from `bone:argument(0)`, after
  its heap is reset, as an entry point's data parameter is read today.
- **Limits.** The host sets fuel, call depth and memory as for `bone run`. The
  module reports each phase through its one other import, and the host then
  sets the fuel to `steps` or `other_steps`.
- **The outcome.** Code, span and message come from the failure globals every
  module exports. A module of probes also exports its call depth and the address
  of its text, which the host reads after a stop too, as it reads
  `bone_test_explanation` today. The text is the outcome of `probe:N`, the
  position from `holds:T`, or the calls `test:N` recorded.

### 4.3 The two entry points

`compiler/main.bone` keeps its `@entry` without the `resolution` parameter; it
takes `ReadDirectory` twice, `Directory`, `Console`, `ErrorConsole` and
`Authority`. Its body moves to a public function `run<effects E>`, which takes
`borrow capability PackagePaths` and `borrow capability ProbeModules` too, and
in place of `Console` and `ErrorConsole` two functions `write` and
`write_error` with the effects `E`. The entry point passes `console.write` and
`errors.write`, its `Authority`, from which `run` mints the `HostOnlyEntry` of
4.4, and two private capabilities of the same module:

```bone
/// Resolves a path as text alone, without the operating system: the compiler
/// run as a program.
capability WrittenPaths: PackagePaths {
    function resolve(path: Text) -> Text effects { pure } { return normalized(path) }
}

/// Runs nothing: the compiler run as a program.
capability NoProbeModules: ProbeModules {
    function load(contents: Bytes) -> capability ProbeModule
    authority { result derives_from Self }
    effects { fails<Refused> }
    {
        fail Refused { reason = "only the compiler in bone can run probes" }
    }
}
```

`compiler/embedded/main.bone` is an entry point of about 25 lines that takes the
same prelude capabilities and these two from the host and calls
`compiler.main.run` with them, `console.write` and `errors.write`.
Its manifest is `dependency compiler = ".."`. A directory with a manifest is a
package of its own, so it is no part of `compiler/`.

In `load.bone`, a rooted build calls `resolve` in place of `Configuration.read`,
and an unresolvable path is a `Refused`, not a text recognized by not beginning
with `/`.

### 4.4 Building it

`bone build` keeps refusing such an entry point. The compiler gets a mode beside
`--build` and `--build-tests`, `--build-embedded`, which leaves out the check
behind `BONE-RUN-003` and which no command of `bone` uses. Leaving it out takes
a `HostOnlyEntry` (`compiler/main.bone`), a capability from `Authority` that
`run` mints for this mode alone and passes to `build_host_only_paths` and
`build_host_only_module`. Only CMake runs it,
and a test that shows what comes of it (section 5):

| Module | Built from | By | Used for |
| --- | --- | --- | --- |
| A | `compiler/` | the seed | building the next two |
| E | `compiler/embedded/` | A, `--build-embedded` | embedded in `bone`, with Wasmtime's compilation of it |
| B | `compiler/` | A | tests only: the comparisons, the fuzzer in CI, and B = C, where `bone build compiler` (E at work) writes C |

`bone` alone still takes two stages. A build with tests takes a third, about 6 s
here. In the prototype E was 863 bytes larger than B, of 3.19 MB.
`compiler/embedded/` is left out of `scripts/source-digest.sh`, as the seed is
not built from it. `scripts/update-seed.sh` does not change. CI's fuzzing jobs
build no tests, so they name B's target, `bone_compiler_module`.

### 4.5 The host

About 260 lines of C in `src/wasm_cli.c` and `src/wasm_host.c`, and 45 removed
(`resolution_read`): `resolve` with `realpath` as now, 50; `load`, which mints
the handle and keeps the module until the compiler returns, 60; `call`, 90; the
phase import and what a module leaves, 30; a thread kept for the calls, 30.

These imports are defined only for the program `open_compiler` opened, the
embedded module, which carries a mark no other program gets; for every other
module the table lacks them.

The host keeps one thread for each module it has loaded, the compiler's own
included, since each needs a stack sized for its own frames.

A correction to probes.md, 4.4: handing a call to a kept thread and back took
5 µs in a small C test here, on top of the 0.6 µs of the call (a new thread:
34 µs). For the 40,000 to 80,000 calls of the largest diffs that is 0.2 to 0.4 s.

### 4.6 `compiler/bone.package`

```text
confine Directory to main, wasm_build
confine Console, ErrorConsole to main
confine ReadDirectory, host::PackagePaths to main, load, report, tools, contract_view, patch, merge, wasm_build
confine host::ProbeModules to main, tools, contract_view, evidence, behavior, patch
confine host::ProbeModule to main, tools, evidence, behavior, probes
confine Authority to main
confine main::HostOnlyEntry to main, wasm_build, wasm
```

`compiler/embedded/bone.package`:

```text
dependency compiler = ".."
confine Authority to main, compiler.main
```

The `ProbeModules` and `ProbeModule` lines came with the stages of the probes
that need them. `Console` and `ErrorConsole` stay in `main`, since the commands
are given `console.write` and `errors.write` as functions. `Configuration` is
gone, since nothing in the compiler takes it any more. Tried: with the
new lines `compiler/`, `compiler/embedded/` and `examples/lexer` check, and a
function in `digest` that takes a `ProbeModules` is `BONE-BOUNDARY-001`.

## 5. Safety

What keeps other programs out is that the host does not serve them. The name is
not a secret:

| A program that | Gets |
| --- | --- |
| names `PackagePaths` without declaring it | `BONE-TYPE-009`, as for any unknown name |
| copies the declaration | a capability of its own: it checks, and `bone build` and `bone run` refuse its entry point with `BONE-RUN-003` |
| depends on `compiler/`, as `examples/lexer` does, and imports the interface | the same. It can name the type, since only public declarations can be imported and `compiler/embedded/` must import it. It can implement the interface in Bone, which reaches no host operation |
| writes `PackagePaths {}` | `BONE-TYPE-015`, an interface cannot be built |
| is built with the hidden mode, or is a module written by hand | `bone run` stops before any code runs: ``unknown import: `bone::PackagePaths.resolve` has not been defined`` |

`tests/bootstrap/host_capabilities.py` (`host_capabilities` in CTest) holds each
row for both capabilities, a module written byte by byte included. `bone run` on E itself ends as in the
last row. Code under a probe gets none either: a module of probes is given only
`bone:argument` and the phase import.

**With internal authority, later.** [internal-authority.md](internal-authority.md)
has the same case in section 2: `Payments`, which "the embedding host supplies",
is declared in a module of the package. Every value still derives from what the
entry point received, and `WrittenPaths` and `NoProbeModules` are built only in
the module that declares them, as its minting rule demands. `Authority` has no
part in this: it is for permissions with no host operation behind them.

## 6. Bootstrap and landing order

The seed only ever builds `compiler/`, whose entry point stays ordinary, and it
compiles the declarations and the calls through an interface today. So nothing
waits for a seed update to be built.

`bone_seed` is another matter. It is `bone` with the seed embedded, for the
tests that take the seed as a second opinion, and `bone` asks of it what it
asks of E. The seed is built from `compiler/`, so it takes only the prelude's
capabilities: with a seed from after stage 1 it resolves paths as text, which
is enough for the corpus and `compiler/`, where no package is reached through a
symbolic link. With a seed from before, whose `resolution` nobody answers any
more, `bone_seed` fails on every package with a dependency;
`tests/seed-differs.txt` lists those until the next seed. From stage 2 on
`bone_seed` can run no probe, whatever the seed's age, since the seed always has
`NoProbeModules`. `scripts/update-seed.sh` empties that list, so what runs
probes is not a case of `tests/programs` but a script of its own, which CTest
runs with `bone` and never with `bone_seed`: `tests/probes/probes.py`.

The order:

1. After stage 6, one change: `host.bone` with `PackagePaths`, `WrittenPaths`,
   `run`, `compiler/embedded/`, `--build-embedded`, stage E in CMake, the host's
   `resolve`, the manifest, and the removal of `resolution`. It is one change
   because the host and the module it embeds must agree on the entry point's
   parameters. The committed seed builds A, and A knows `--build-embedded`.
2. With stage 1 of the probes: `ProbeModules`, `ProbeModule`, `NoProbeModules`
   and their host side. Again the seed only compiles them.
3. The next seed update is the one the probes design already plans after
   its stage 2, so that the seed can build modules of probes itself.

**The language freeze** does not apply. No syntax, rule, prelude declaration,
diagnostic, module interface or `bone` command changes, only the compiler's
source and its host. Waiting for stage 6 only avoids editing the same C files at
once.

## 7. Size

1. **`PackagePaths` replaces `resolution`** (built): the counts are in
   section 9.
2. **`ProbeModules`, in stage 1 of the probes** (built): section 10.

_Tests of stage 1:_ the existing cases of packages reached through symbolic links;
each row of section 5; B = C. ROADMAP's known gap is then deleted, and
[bone-wasm-backend.md](bone-wasm-backend.md) (section 7) gains E.
_Tests of stage 2:_ those of the probes design, whose `compiler/modules.bone`
`host.bone` replaces.

## 8. Open questions

1. **A second package, or the capability at `compiler/`'s own entry point?**
   Touches `@host`: "The host recognizes an entry point's capability parameter
   by its type, which MUST be one of those six prelude capabilities", and
   `@wasm`: "`bone build` refuses an entry point that takes a capability other
   than `Console`, `ErrorConsole`, `Configuration`, `ReadDirectory`, `Directory`
   and `Authority`" (quoted as they read now, with `Authority`).
   _Recommended:_ the second package. Both sentences stay true. The price is one
   small package, a hidden build mode and a third module when tests are built.

2. **One capability or two?** `@host-failure`: "A host that provides an
   operation for a root provides every operation of the root's capability that
   performs an effect the entry point declares on that root." Either way
   satisfies it.
   _Recommended:_ two, so that the manifest can say that the code that reads
   packages cannot run modules.

3. **Does the specification mention them?** `@wasm` says of the embedded
   compiler: "the host resolves the path of each package, the root's and each
   dependency's, before the compiler sees it, so the compiler knows a package by
   the path it resolves to, adding no operation to the language". That stays
   true, and nothing has to be added.
   _Recommended, and added to `@wasm`:_ one sentence after it, so that a reader
   of `compiler/` is not surprised: "The host serves the embedded compiler, and no other program, two
   capabilities that `compiler/` declares: one that resolves package paths, and
   one that runs the modules `bone` builds to try a program's functions."

## 9. Stage 1 as built

Where it differs from the design above, which is corrected:

- The manifest lines of 4.6 named a module `check`, which does not exist.
- A seed from before stage 1 cannot serve `bone_seed` for packages with
  dependencies (section 6).
- The fuzzing jobs of CI used B, which a build without tests no longer makes
  (4.4).
- With `--shown`, the compiler run as a program resolves an absolute
  dependency path, or a `..` above `/`, as text through `WrittenPaths`, where it
  used to refuse some of them as "outside the directory". No command of `bone`
  runs it so.

177 lines of Bone added and 112 removed, most of them the parameter's new name
and type; 102 of C added and 98 removed; 55 of CMake added and 31 removed.

## 10. ProbeModules as built

Where it differs from the design above, which is corrected:

- `call` also requires `limits.call_depth <= 10000`. The stack of a module's
  thread is sized when the module is loaded, before any limit is known, so the
  limit must have a greatest value; it is the one probes use.
- There is one kept thread for each module, not one for all (4.5). `bone run`
  and `bone test` use it too, and the code that started a thread for each call
  is gone.
- The memory is given its full size before the first call and is not grown in
  one. So a machine that has no memory to give is a `Refused`, never a
  "memory limit exceeded" that would be taken for the function's. A call with a
  smaller limit than an earlier one gets a new instance.
- Loading has its own limit of steps, though a module of probes has no start
  function to use them.
- Running out of steps is read from the engine before the failure globals,
  which may still hold the failure of the call before when the steps end while
  the input is being placed.

- `Called.steps`, the steps the running phase took, came with stage 3 of the
  probes: the inputs of one function have a limit together.

Handles of loaded modules are numbers from 2^33 on, in a table of their own. A
handle that is in neither range ends the compiler with
failure code 5, as a wrong handle of a directory does.
