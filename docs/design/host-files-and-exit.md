# Design: files, standard error and exit status in the host profile

Status: approved by the owner on 2026-12-14, with every recommendation in
section 3, and implemented. `ErrorConsole.write` joined module interface
version 1 rather than waiting for version 2, since a module that does not take
an `ErrorConsole` is unchanged. Where the implementation differs from the text
below, the specification (@host, @host-files, @host-failure, @wasm) is
authoritative: `valid_path` is written in Bone rather than an intrinsic, a
missing effect is `BONE-EFFECT-002`, and a `recover` must be exhaustive, so
the listing's `recover` also passes other errors on.
Assumes the parallel `Bytes`/`Byte` design: a prelude type `Bytes`, an
immutable byte string, represented in WebAssembly as a `Text` is
(`[length: i64][bytes…]`).

## 1. Summary

- `bone run --dir=NAME=PATH` grants a directory to the entry point's parameter
  `NAME`, of type `capability Directory` or `capability ReadDirectory`. Both are
  host interfaces in the prelude.
- Operations take paths relative to the capability's directory. Each one reads,
  writes, lists, tests or creates. A path cannot leave the directory: `..`,
  absolute paths and symbolic links are refused.
- They fail with `fails<FileError>`. The host can now raise an error, in the
  interpreter, in the Wasm module interface (version 2, a compatible
  extension) and in `host/bone.mjs`. This closes the known gap in Chapter 7.
- Attenuation: `read_only()` and `subdirectory(path)` return new host
  capabilities that derive from `Self`, under the existing `authority` rule.
- A new prelude capability `ErrorConsole` writes to standard error. The exit
  status stays what the entry point returns (`()` or an `Int64` from 0 to 255),
  and it now works the same way in the JS host.

**What self-hosting and real tools need from it.** The Bone front end must read
a package (a directory tree of `.bone` files and a `bone.package`), report
diagnostics on standard error and exit 1 when the input does not check. The
Bone back end must write a `.wasm` file (bytes). Differential testing runs the
Bone compiler and the C compiler over `tests/programs/` and compares their
output. Tools such as a formatter, a contract differ or a corpus runner list
directories in a stable order, read and write texts, and recover from a missing
file without stopping. All of this must behave the same way under `bone run`,
`bone run --wasm`, a built module and the JS host. Without that, a fixed-point
bootstrap cannot be checked.

## 2. Proposed specification text

### 2.1 Prelude (append to the `src/prelude.bone` listing in @prelude)

```bone
/// Standard error, supplied by the host to an entry point that takes it.
public capability ErrorConsole {
    /// Writes value to standard error, with no added newline.
    function write(value: Text) -> () effects { error_console.write<Self> }
}

/// Why a file operation failed. path is the path the operation was given.
public enum FileError {
    not_found(path: Text),
    already_exists(path: Text),
    not_a_file(path: Text),
    not_a_directory(path: Text),
    symbolic_link(path: Text),
    denied(path: Text),
    too_large(path: Text),
    other(path: Text, reason: Text),
}

public enum EntryKind { file, directory, link, other }

public record Entry {
    name: Text,
    kind: EntryKind,
}

/// Whether path is a path relative to a directory capability (@files).
@intrinsic("path.valid")
public function valid_path(path: Text) -> Bool
effects { pure }

/// A directory the host grants for reading, given with `--dir=NAME=PATH`.
public capability ReadDirectory {
    function read_text(path: Text) -> Text
    effects { filesystem.read<Self>, fails<FileError> }
    requires { valid_path(path) }

    function read_bytes(path: Text) -> Bytes
    effects { filesystem.read<Self>, fails<FileError> }
    requires { valid_path(path) }

    /// The entries of the directory at path, ordered by name, bytewise.
    function entries(path: Text) -> List<Entry>
    effects { filesystem.read<Self>, fails<FileError> }
    requires { valid_path(path) }

    /// What path names, without following a final symbolic link, or none.
    function kind(path: Text) -> Option<EntryKind>
    effects { filesystem.read<Self>, fails<FileError> }
    requires { valid_path(path) }

    function exists(path: Text) -> Bool
    effects { filesystem.read<Self>, fails<FileError> }
    requires { valid_path(path) }

    /// The directory at path, with the same access.
    function subdirectory(path: Text) -> capability ReadDirectory
    authority { result derives_from Self }
    effects { filesystem.read<Self>, fails<FileError> }
    requires { valid_path(path) }
}

/// A directory the host grants for reading and writing.
public capability Directory {
    // read_text, read_bytes, entries, kind, exists: as in ReadDirectory.

    function subdirectory(path: Text) -> capability Directory
    authority { result derives_from Self }
    effects { filesystem.read<Self>, fails<FileError> }
    requires { valid_path(path) }

    /// The same directory, for reading only.
    function read_only() -> capability ReadDirectory
    authority { result derives_from Self }
    effects { pure }

    /// Creates the file at path or replaces its contents.
    function write_text(path: Text, contents: Text) -> ()
    effects { filesystem.write<Self>, fails<FileError> }
    requires { valid_path(path) && path != "" }

    function write_bytes(path: Text, contents: Bytes) -> ()
    effects { filesystem.write<Self>, fails<FileError> }
    requires { valid_path(path) && path != "" }

    /// Creates one directory; its parent must exist.
    function create_directory(path: Text) -> ()
    effects { filesystem.write<Self>, fails<FileError> }
    requires { valid_path(path) && path != "" }
}
```

(The listing in the specification spells out every `Directory` operation. The
comment line above only keeps this document short.)

### 2.2 Host profile (replaces the body of @host)

````typst
`bone run` supplies these capabilities, and the program arguments as the entry point's data parameters (@entry). The standard prelude declares `Console`, `ErrorConsole`, `Configuration`, `ReadDirectory` and `Directory` with exactly these operations (@prelude). The host recognizes an entry point's capability parameter by its type, which MUST be one of those five prelude capabilities. A program that declares its own capability with one of these names hides the prelude's, and `bone run` does not supply it. An entry point that takes a capability parameter of any other type does not start (`BONE-RUN-003`). The host checks every grant and reads every argument before any Bone code runs.

*Roots.* A parameter of type `capability Directory` or `capability ReadDirectory` is a _root_. `--dir=NAME=PATH` grants the directory at `PATH` to the root parameter named `NAME`. Every root MUST be granted exactly once, and every `--dir` MUST name a root; the order of the options has no meaning. `PATH` is resolved once, before the program starts, following symbolic links, and MUST name a directory the host can open. From then on the root is that directory, even if it is renamed. The parameter's type decides the access: nothing can be written through a `ReadDirectory` root, whatever the file system would allow. A missing, unknown or repeated grant, a malformed `--dir`, and a `PATH` that is not an openable directory are usage errors: `bone run` exits with status 2 and the program does not start, as for bad arguments (`bone: no --dir for the parameter 'source: capability ReadDirectory'`, `bone: --dir=out names no Directory or ReadDirectory parameter of launch`, `bone: --dir=source=src: not a directory`).

#spec-table(
  (1.5fr, 2fr),
  ([Operation], [Behavior]),
  (
    ([`Console.write(value: Text) -> ()`], [Writes the bytes to standard output, with no added newline.]),
    ([`ErrorConsole.write(value: Text) -> ()`], [Writes the bytes to standard error, with no added newline.]),
    ([`Configuration.read(key: Text) -> Option<Text>`], [The value given with `--config=KEY=VALUE`, or `Option.none`. The process environment is never consulted.]),
    ([`read_text`, `read_bytes`], [The contents of the regular file at `path`, unchanged and not validated.]),
    ([`entries`], [One `Entry` for each name in the directory at `path` except `.` and `..`, ordered by name, bytewise.]),
    ([`kind`, `exists`], [What `path` names, or `Option.none` and `false` when it names nothing.]),
    ([`subdirectory`], [A capability for the directory at `path`, with the receiver's access.]),
    ([`read_only`], [A `ReadDirectory` for the receiver's directory.]),
    ([`write_text`, `write_bytes`], [Creates the regular file at `path`, or replaces its contents, with exactly these bytes.]),
    ([`create_directory`], [Creates the directory at `path`.]),
  ),
)

There is no console input, network, clock, randomness or environment in the host profile, and a file is reachable only through a root (@files).

```text
bone run [--wasm [-O]] [--diagnostic-format=human|json] [--max-steps=N] [--max-depth=N]
        [--config=KEY=VALUE ...] [--dir=NAME=PATH ...] <file.bone|package|module.wasm> [-- arguments...]
```
````

### 2.3 Files and directories (new section after @host)

````typst
== Files and directories <files>

*Paths.* The `path` of an operation is a `Text` relative to the capability's directory. `""` names the directory itself; any other path is one or more components joined by single `/` bytes. A component is 1 to 255 bytes, is not `.` or `..`, and contains no `/`, `\` or NUL byte; a path is at most 4096 bytes. `valid_path(path)` is exactly this rule. Every operation `requires` it, so an absolute path, `..`, `a//b` or `a/` is a defect (`BONE-RUNTIME-REQUIRE-VIOLATION` at the call) and never reaches the host. A path that comes from outside the program can be tested with `valid_path` first.

*Resolution.* The host resolves a path one component at a time from the capability's directory. Every component but the last MUST name a directory that is not a symbolic link; the last is looked up without following a symbolic link. A missing component fails with `not_found`, a component that is not a directory with `not_a_directory`, and a symbolic link on the path with `symbolic_link`, except that `kind`, `exists` and `entries` report a final symbolic link as `EntryKind.link`. No symbolic link below a root is ever followed, so no path reaches a file outside the root through one. Hard links are not detected, and on a case-insensitive file system two texts may name one file.

*Errors.* Every error holds the `path` the operation was given, never a host path, so a message is the same on every machine.

#spec-table(
  (1fr, 2.6fr),
  ([Error], [When]),
  (
    ([`not_found`], [A component does not exist; for a write or `create_directory`, a parent does not.]),
    ([`already_exists`], [`create_directory` on a path that names anything.]),
    ([`not_a_file`], [Reading or writing a path that names a directory, device, socket or FIFO. A file that is not regular is never opened.]),
    ([`not_a_directory`], [`entries` or `subdirectory` on something other than a directory, or a component before the last that is not one.]),
    ([`symbolic_link`], [A symbolic link on the path, other than the final one that `kind`, `exists` and `entries` report.]),
    ([`denied`], [The operating system refused access.]),
    ([`too_large`], [Reading a file longer than 64 MiB (67,108,864 bytes); the size is checked before reading.]),
    ([`other`], [Any other failure of the operating system; `reason` is the host's description and is not stable across hosts.]),
  ),
)

`kind` and `exists` report a missing name as `Option.none` and `false`; they fail only when the path cannot be followed. A write is not atomic: a failed write may leave a partial file. Files are created with mode `0666` and directories with `0777`, less the process's umask.

*Attenuation.* `read_only()` and `subdirectory(path)` return a new capability, minted by the host, whose authority derives from the receiver (@wrappers): an effect performed on it counts as an effect on the receiver's source, as a wrapper's does. The receiver is borrowed, so a program keeps its `Directory` and can give a library a `ReadDirectory` of one subdirectory. `subdirectory` fails unless `path` names a directory; operations through the new capability resolve their paths from that directory and cannot reach above it. A program may implement `ReadDirectory` or `Directory` in Bone (@interfaces), as a fixed tree in a test for example; its `subdirectory` can only fail, since a capability written in Bone cannot mint one that derives from `Self`.

*Budgets.* Each host operation counts one host call. In the interpreter the texts and bytes it returns count against the text budget, and each `Entry` of `entries` counts one value and one step; in WebAssembly they count against the memory limit (@wasm).

#listing([A tool with two roots. `bone run bundle.bone --dir=source=notes --dir=target=out` writes `out/bundle.txt` and exits with 0, or with 3 when it skipped a file it may not read. If `out/bundle.txt` is a directory, the run stops with `unhandled failure: FileError.not_a_file("bundle.txt")` at the call of `write_text`.], ```bone
module bundle

@entry
public function bundle(source: capability ReadDirectory, target: capability Directory,
    errors: capability ErrorConsole) -> Int64
effects { filesystem.read<source>, filesystem.write<target>, error_console.write<errors>, fails<FileError> }
{
    let found = try source.entries("")
    var bundled = ""
    var skipped = 0
    for entry in found {
        if entry.kind == EntryKind.file {
            bundled += try source.read_text(entry.name) recover {
                denied(path) => {
                    errors.write("skipped " + path + "\n")
                    skipped += 1
                    ""
                }
            }
        }
    }
    try target.write_text("bundle.txt", bundled)
    return if skipped == 0 { 0 } else { 3 }
}
```)
````

### 2.4 Failure raised by the host (replaces "Known gaps" in Chapter 7)

````typst
== Failure raised by the host <host-failure>

A host operation may declare `fails<E>`. When the host raises an error, the call ends as if the operation's body had executed `fail e` at the call: `ensures` is not checked, the pattern lines of the `fails` block of the operation's interface, if it has one, are checked against the error, and the error propagates to the caller's `try` like any other. A failure that reaches the host is `BONE-RUNTIME-UNHANDLED-FAILURE` at the operation call (@unhandled). An error that is not of one of the operation's declared error types stops the run with `BONE-RUNTIME-TYPE-INVARIANT`.

An embedding host may provide an operation that is a bodyless member of a capability, is not generic, takes no `inout` parameter and has only effects on `Self` and `fails<E>` in its row, possibly none. Its parameters, result and error types are data the host can build: `Int64`, `Bool`, `Text`, `Bytes`, `()`, and tuples, lists, records and enums of those. Its result may also be a capability that derives from `Self`, which the host mints.
````

Status table: `fails<E>` raised by the host → Implemented.

### 2.5 Exit status (added to @entry and to the "Exit status" appendix)

````typst
The entry point chooses the exit status with its result: `()` is status 0, an `Int64` from 0 to 255 is that status, and any other `Int64` is `BONE-RUN-002` with status 1. A runtime error or an unhandled failure is status 1. This is the same for `bone run`, `bone run --wasm`, `bone run module.wasm` and `main` in `host/bone.mjs` (@wasm). What a program writes with `ErrorConsole` comes before any runtime error the driver prints; with `--diagnostic-format=json` it is the base64 field `error_console` of the `bone.run-result` object, which becomes version 2.
````

### 2.6 WebAssembly (changes to @wasm and `docs/wasm-backend.md`, Module interface)

> The module interface is version 2. It extends version 1, and a host of
> version 2 runs both:
>
> - *Imports.* `ErrorConsole.write (handle, text) -> 0`, and one import
>   `ReadDirectory.<operation>` or `Directory.<operation>` per reachable
>   operation, taking the handle and the arguments as in version 1.
> - *Outcomes.* An import of an operation whose row has
>   `fails<E1> … fails<En>`, in declaration order, returns the address of an
>   object `[tag][value]` built with `bone_alloc`. Tag 0 means the operation
>   returned `value`. Tag k from 1 to n means it failed with `value`, of type
>   `Ek`. The module's dispatch unit then makes the failure pending, at the
>   call's span, exactly as a `fail` would. An operation without `fails`
>   returns its result directly, as in version 1.
> - *Minted capabilities.* A capability result is a handle the host chooses:
>   not 0 and not the handle of any other capability in the same entry call.
>   The module boxes it as a capability of the declared result type. A handle
>   is valid until the entry call returns. An operation on a handle that the
>   host did not give for that capability fails with code 5, as in version 1.
> - *Values.* `FileError`, `EntryKind` and `Entry` use the representation of
>   any enum and record. `Bytes` uses the one in the `Bytes` design.
> - *Description.* The format is unchanged and `version` is 2. A root
>   parameter is a capability parameter (kind 11) whose type name is
>   `Directory` or `ReadDirectory`. The host binds it by the parameter's
>   `name`.
>
> `bone build` accepts entry points that take `ErrorConsole`, `ReadDirectory`
> and `Directory` parameters. The directories are granted when the module runs.
> `bone run module.wasm --dir=…` serves the same operations through the same C
> host code as the interpreter, so the two back ends agree by construction.

`host/bone.mjs` gains:

- `options.writeError(bytes)`: by default standard error in Node and
  `console.error` elsewhere.
- `options.directories`: an object from root parameter names to roots. A root
  is a path string (Node only, served with synchronous `node:fs` calls under
  the same rules, using `lstat` on each component) or a `Map` from paths to
  `Uint8Array` (files) and `null` (directories). The host updates the `Map` on
  writes, for browsers and tests.
- `program.main(args)`: runs the entry and returns the exit status `bone run`
  would use, a number. It throws `BoneFailure`, which carries `code`
  `BONE-RUN-002` for an `Int64` outside 0 to 255.

A missing or extra root throws a `TypeError` with `bone run`'s message.

### 2.7 Diagnostic codes

No new compile-time codes are needed. Misusing the new API is caught by the
existing checks:

| Mistake | Existing code |
| --- | --- |
| No `try` on a call that can fail | `BONE-FAIL-001` |
| An effect missing from a declared row | `BONE-EFFECT-005` |
| Building `Directory {}` | `BONE-TYPE-015` |
| A Bone implementation with an extra effect | `BONE-EFFECT-011` |
| `write_text` on a `ReadDirectory` | The type checker's "no such operation" code |

A host capability type the host does not serve keeps `BONE-RUN-003`. A bad
`--dir` is a usage error (status 2, `bone.cli-error` kind `usage`). It has no
code, exactly as bad program arguments have none. No new numbered Wasm failure
code is needed: an error the host raises is a pending failure, not a trap.

## 3. Decisions the owner must make

1. **How does `--dir` bind to entry parameters?** Recommendation: by parameter
   name (`--dir=source=src` binds `source`). The command line then reads like
   the signature, the option order is irrelevant, and renaming a parameter is
   a visible interface change. Alternative: by declaration order among root
   parameters (`--dir=src`), which is shorter but silently swaps roots when
   parameters are reordered.
2. **Standard error: a separate capability, or an operation on `Console`?**
   Recommendation: a separate prelude capability, `ErrorConsole`, with the
   effect `error_console.write`. The alternative is `Console.write_error`. It
   would break every Bone implementation of `Console` (`BONE-TYPE-023`; three
   corpus programs and the spec's `QuietConsole`), and it gives anyone handed
   stdout the authority to write stderr too.
3. **How is a directory attenuated?** Recommendation: host-minted capabilities,
   `read_only()` and `subdirectory(path)`, declared with
   `authority { result derives_from Self }`. They borrow the receiver, and they
   are the only new host-boundary machinery. The alternative is Bone wrappers
   only: a prelude `ReadOnlyDirectory` wrapper. It moves the `Directory` into
   the wrapper, so the program cannot keep writing, and it allows no
   subdirectory at all, because a wrapper carries no data such as a prefix.
4. **Symbolic links below a root.** Recommendation: never follow them, and
   fail with `FileError.symbolic_link`. This is exact, free of races in C
   (`openat` with `O_NOFOLLOW` on each component) and identical in Node. The
   alternative is to follow a link whose target stays inside the root. That
   needs `realpath` and prefix checks, and it is racy and harder to make
   identical across hosts.
5. **How does an entry point choose the exit status?** Recommendation: keep
   the current rule. `-> ()` is 0, `-> Int64` from 0 to 255 is that status,
   and a runtime error or unhandled failure is 1. Add `program.main` to the JS
   host so all four hosts agree. Alternatives: a prelude `enum ExitStatus`
   result, or `fails<Exit>` on the entry point. Both add a special type to an
   entry point that today is an ordinary function.

## 4. Implementation sketch

| Area | Change | Lines |
| --- | --- | --- |
| `src/prelude.bone` | The declarations of 2.1 | ~130 |
| `src/intrinsic.c`, `src/interpreter_data.c`, `src/wasm_emit_data.c` | `path.valid` in both back ends | ~90 |
| `include/bone/compilation.h`, `src/compilation.c` | `BoneHostValue` kinds `BYTES`, `LIST`, `RECORD`, `ENUM`, `CAPABILITY` and `FAILED` (`{index, error}`). The host-operation rule of 2.4. `bone_host_registry_allow` for minted roots, per capability type; a run-scoped table of minted roots | ~300 |
| `src/interpreter.c` (`run_operation` host path) | Turn `FAILED` into the same failure flow `fail` makes, located at the call span. Import minted capabilities and check them with the existing `validate_authority`. Charge entries | ~150 |
| new `src/host_files.c`, `src/main.c` | `--dir` parsing and binding by name. Root fds. Component-wise resolution with `openat`/`fstatat`/`mkdirat`/`fdopendir` and `O_NOFOLLOW`. A non-blocking open plus `fstat` to refuse non-regular files. The errno-to-`FileError` table. Sorted listings. `ErrorConsole` and the `error_console` JSON field. One implementation shared by the interpreter path and the Wasm path | ~650 |
| `src/wasm_cli.c` | New imports. Outcome objects. A handle table for minted roots. `host_supplies` widened | ~250 |
| `src/wasm_emit.c`, `src/wasm_emit_body.c` | The dispatch unit of an outcome import (unpack the tag; set `bone.pending` or return the value). Boxing capability results by declared type. The rule for which interfaces the host serves: a `ReadDirectory` import is reachable when `Directory.read_only`/`subdirectory` is | ~200 |
| `src/program_description.c` | Version 2; accept 1 | ~15 |
| `host/bone.mjs` | `writeError`, `directories` (Node fs and `Map`), outcomes, the handle table, `main`, version 2 | ~260 |
| `tests/programs/run.py`, `js_host.py` | `"dirs"` and `"links"` in `case.json`. Copy the fixture into a fresh temporary directory per run and back end, and pass `--dir` | ~80 |
| docs | Specification sections, `wasm-backend.md` Module interface v2, `feature-status.md` | ~300 |

That is about 2,100 lines of code, plus tests.

**Hard parts.**

1. *Minted capabilities.* The host-operation support rule and the Wasm
   "which interfaces does the host serve" rule assume today that a host
   capability comes from an entry parameter. Both must also admit a
   capability produced by a reachable host operation.
2. *Errors raised by the host.* They must enter the existing pending-failure
   path at the right span in both back ends, including the interface's
   `fails` pattern check and propagation through Bone wrappers.
3. *Identical behavior across three file-system front ends.* These are POSIX
   in C under the interpreter and under `--wasm` (shared code, so free), Node
   `fs`, and the in-memory `Map`. The fixed errno table, bytewise sorting and
   "the error carries the given path" rule are what make the outputs
   comparable. The Node path is racy (`lstat` then `open`), which is
   documented, not fixed.
4. *macOS and Linux differences.* `O_NOFOLLOW` on the final component returns
   `ELOOP` on Linux and macOS alike. `EFTYPE` and `EMLINK` must be mapped too.
   Directory listing order is never used.

**Commits.** Each one works and is tested, and each updates the specification
in the same change.

1. `ErrorConsole` in the prelude, `bone run`, `--wasm`, the description and
   `bone.mjs`, plus the JSON field (run-result version 2) and its tests.
2. `FileError`, `EntryKind`, `Entry`, `valid_path` (intrinsic, both back ends)
   and `bone test` corpus tests.
3. Errors raised by the host and the wider `BoneHostValue`, in the interpreter
   and the C embedding API, tested in `tests/compilation_tests.c`. The Wasm
   outcome convention comes in commit 4, with the first imports that use it.
4. `ReadDirectory` with its read operations, `--dir` and `ReadDirectory` roots
   in both back ends and `bone.mjs`, the corpus harness, and the corpus cases
   for reading.
5. `Directory` writes and `create_directory`.
6. `subdirectory` and `read_only`: minted capabilities in all hosts.
7. `read_bytes`/`write_bytes` once `Bytes` exists. If `Bytes` lands first, they
   fold into commits 4 and 5.
8. `program.main` in `bone.mjs`, the exit-status text, and the move of the
   "Later" rows (`Bytes` waits on nothing now; validated deserialization now
   has a host boundary).

## 5. Tests

**Program corpus** (`tests/programs/`, interpreter, `--wasm`, `--wasm -O`
and the JS host with both Node paths and `Map` roots). Fixtures live in the
case directory and are copied before each run:

- `files_read_text`: print a fixture file, then recover `not_found` for an
  absent one and print `missing`.
- `files_unhandled_not_found`: the entry declares `fails<FileError>`. Expect
  status 1 and `unhandled failure: FileError.not_found("absent.txt")` at the
  call's line and column.
- `files_entries_sorted`: files `b`, `a`, `B`, directory `sub` and a link
  print as `B file`, `a file`, `b file`, `link link`, `sub directory`.
- `files_kind_exists`: a file, a directory, an absent name, a final link, and
  a link as an intermediate component (fails `symbolic_link`).
- `files_write_read_back`: create, overwrite (shorter contents replace
  longer), write into a missing parent (`not_found`), write onto a directory
  (`not_a_file`), write onto a link (`symbolic_link`, and the target is
  unchanged).
- `files_create_directory`: create, again (`already_exists`), with a missing
  parent (`not_found`).
- `files_invalid_path`: one run per form, as a program argument: `/etc/passwd`,
  `..`, `a/../b`, `a//b`, `a/`, `.`, a 256-byte component and a NUL byte. Each
  is `BONE-RUNTIME-REQUIRE-VIOLATION` at the call. A guarded run checks
  `valid_path` first and prints `invalid`.
- `files_valid_path_table`: `bone test` over `valid_path` on accepted and
  rejected texts, including `""` and invalid UTF-8.
- `files_symbolic_link_refused`: `inside/escape -> ../../outside`. Reading
  through it gives `symbolic_link`, and no outside bytes are printed.
- `files_subdirectory`: a subdirectory capability reads below it.
  `subdirectory` on a file gives `not_a_directory`, and on a missing path
  `not_found`. Its effect is declared on the parent parameter only.
- `files_read_only_view` and `files_read_only_root`: `read_only()` passed to a
  library function that takes `borrow capability ReadDirectory`, and a
  `ReadDirectory` entry root. The `Directory` stays usable after the call.
- `files_two_roots_by_name`: the same run with the `--dir` options swapped
  prints the same output.
- `files_wrapper_propagates`: a Bone wrapper over `Directory` passes
  `FileError` through `try`, and the caller recovers it.
- `files_text_not_validated`: invalid UTF-8 bytes round-trip, and `length`
  counts as for host text.
- `files_bytes_round_trip` (after `Bytes`): write the bytes 0 to 255 and read
  them back.
- `error_console_write`: interleaved stdout and stderr. The JSON run shows
  `console` and `error_console`.
- `error_console_then_panic`: stderr output comes before the runtime-error
  line.
- `exit_status_tool`: returns 3 after a recovered error. Status 3 in all
  hosts, and from `program.main` in the JS host.

**CLI tests** (`tests/run_cli`): a missing `--dir` for a root, a `--dir`
naming no root, a repeated name, `--dir=x` without `=PATH`, a `PATH` that is
a file or absent (all status 2, human and JSON). A root given to a
`Configuration` parameter name. `bone build` of a files program followed by
`bone run module.wasm --dir=…`. A slow-labelled `too_large` case with a sparse
file of 64 MiB + 1 bytes.

**C unit tests.**

- `effectcheck_tests.c`: `BONE-EFFECT-005` for a missing `filesystem.write<t>`.
  An effect through `t.subdirectory("x")` is charged to `t`. `BONE-EFFECT-011`
  for a Bone `ReadDirectory` implementation with an extra effect.
- `typecheck_tests.c`: `BONE-FAIL-001` without `try`, `BONE-TYPE-015` for
  `Directory {}`, and the "no such operation" error for `write_text` on a
  `ReadDirectory`.
- `compilation_tests.c`: the registry accepts a bodyless operation with
  `fails<E>` and a `Self`-derived capability result. It rejects one whose
  error type holds a function. A `FAILED` value with a wrong index or
  mistyped error gives `BONE-RUNTIME-TYPE-INVARIANT`. A host-raised error is
  recovered by `recover`, skips `ensures`, and is checked against an
  interface `fails` block.

## 6. What it does NOT do

- No deleting, renaming, appending, partial or streaming reads, metadata
  (sizes, times, permissions), file watching or locking. Writes are not
  atomic.
- No creating parent directories (`mkdir -p`), and no path library. Joining
  is `a + "/" + b`, and splitting waits on the text slicing design.
- No ambient file system: no working directory, no absolute paths, no
  environment, no standard input, no process spawning.
- It does not follow symbolic links below a root, and it does not detect hard
  links or normalize case.
- No Windows host and no WASI. The module interface stays plain imports, and
  the Component Model remains under Later.
- No budget for file bytes beyond the existing text and memory limits and the
  fixed 64 MiB file limit, and no limit on how much a program writes.
- No change to how tests get authority: `bone test` grants no directories. A
  test uses a Bone implementation of `ReadDirectory`.
