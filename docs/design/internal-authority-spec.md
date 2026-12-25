# Specification text: internal authority, stages 1 and 2

Status: approved by the owner on 2026-12-23: the text of stages 1 and 2 and
every recommendation of section 5. The text of `with` (section 3) waits for
stage 3. It gives the text of stage 1 (minting in the
declaring module, design 3.2) and stage 2 (`Authority`, design 3.4, with the
test parameter of question 7), the text of `with` on capabilities (3.3),
which is built with data on capabilities (stage 3), the questions the text
must settle (section 5), the measured impact (section 6) and what
`compiler/` would use (section 7). Stages are those of
[internal-authority.md](internal-authority.md), section 10.

Each rule says where it goes: the section label and the sentence it follows
or replaces. "Decided" quotes the design or its section 11, which the owner
accepted on 2026-12-19.

## 1. Codes

Question 13 decided: "`BONE-BOUNDARY` for manifest rules, `BONE-AUTHORITY`
for derivation in source". `BONE-AUTHORITY` has only `001`; codes are not
reused after they are retired (`BONE-PARSE-015`), so the next free numbers
are taken. `BONE-TYPE` ends at `043`.

| Code | Phase | Stage | Meaning |
| --- | --- | --- | --- |
| `BONE-AUTHORITY-002` | types | 1 | A capability literal, or `with` on a capability, outside the module that declares the capability. |
| `BONE-AUTHORITY-003` | types | 2 | A capability that implements `Authority`. |
| `BONE-TYPE-044` | types | 2 | A test parameter of a capability type other than `Authority`. |

The two `BONE-AUTHORITY` codes go in the table after "Type parameters, the
recursion of generic functions and the authority of returned values and of
places … have these codes:" and in `@codes`, each after the row of
`BONE-AUTHORITY-001`. `BONE-TYPE-044` goes in `@codes` only, after
`BONE-TYPE-043`, as most `BONE-TYPE` codes are.

## 2. Stage 1: minting in the declaring module

Decided (3.2): "A capability literal `C { … }` is allowed only in the module
that declares `C` (`BONE-AUTHORITY-002`); other modules call a function of
it, whose `authority` clause shows the derivation." Question 5: "every
[capability]: one rule; a fake comes from a function of its module."

**2.1 `@capabilities`.** After "An interface cannot be built
(`BONE-TYPE-015`).", insert:

> A capability is built only in the module that declares it: a capability
> literal `C { … }` anywhere else is `BONE-AUTHORITY-002`, even when `C` is
> public and imported. Another module gets one by calling a function of that
> module. A module of the same path in another package is another module
> (@packages), and a literal in a lambda, a test or a contract is in the
> module it is written in. Decided by the owner on 2026-12-19.

**2.2 `@wrappers`.** After "The source may be given as the interface's type,
in which case any implementation of it may be passed.", insert:

> Since a wrapper is built only in its own module (@capabilities), importing
> it grants its name, not the power to wrap a capability in it: a module
> that holds a `Files` and needs a `ReadOnlyFiles` calls `restrict` below.

**2.3 `@boundaries`, "Wrappers count by their own type".** Replace "and so
does a function that builds it from a `Files`" with:

> and so does a function of its module that builds it from a `Files`, the
> only place one can be built (@capabilities)

**2.4 Guarantees.** Replace the bullet "Imports grant names, never authority,
and there is no hidden clock, locale, environment or global state." with:

> - Imports grant names, never authority: importing a capability grants its
>   name, not the power to build one (@capabilities). There is no hidden
>   clock, locale, environment or global state.

**2.5 Status table** of the chapter: a row "Capabilities built only in the
module that declares them (`BONE-AUTHORITY-002`)", Implemented when built.

**2.6 Changes.** One line in the chapter that question 4 settles: "A
capability literal is allowed only in the module that declares the
capability (`BONE-AUTHORITY-002`); a program that built one elsewhere calls
a function of the declaring module (@capabilities)."

**2.7 Diagnostic.** At the capability's name in the literal. Message, naming
the capability as `@boundaries` does: `capability clocks::FixedClock is
built only in module clocks; call a function of that module`. Questions 2
and 3 settle what else the literal reports.

**2.8 Example.** With question 1 settled as recommended:

```bone
module clocks

public capability FixedClock {
    function now() -> Int64 effects { pure } {
        return 1_700_000_000
    }
}

public function fixed() -> capability FixedClock effects { pure } {
    return FixedClock {}
}
```

```bone
module report

use clocks.{FixedClock, fixed}

function stamp() -> Int64 effects { pure } {
    let clock = FixedClock {}
    return clock.now()
}

function stamp_fixed() -> Int64 effects { pure } {
    let clock = fixed()
    return clock.now()
}
```

```text
report.bone:6:17: error[BONE-AUTHORITY-002]: capability clocks::FixedClock is built only in module clocks; call a function of that module
```

`stamp_fixed` checks. Today it is `BONE-TYPE-015` at `clock.now`, which is
question 1.

## 3. `with` on a capability (built in stage 3)

Decided (3.3): "`x with { f = e, … }` on a capability builds a new value of
the same type with the same source and the named fields changed. It is
allowed only in the declaring module, names data fields only, and `x` may
be borrowed: the result derives from `x`." Before stage 3 a capability has
no data field, so every such update would name nothing that exists; this
text is approved now and inserted with stage 3.

**3.1 `@record-update`.** In the first bullet, replace "`BONE-TYPE-011`
otherwise" with "or of a capability type (below); `BONE-TYPE-011`
otherwise". After that bullet, insert:

> - *On a capability.* In the module that declares a capability `C`,
>   `x with { f = e, … }` where `x` has type `capability C` builds a new `C`
>   with the same source and the named data fields changed. The braces name
>   data fields only: the source or an unknown name is `BONE-TYPE-013`. `x`
>   is read, not moved, so it may be a `borrow` parameter or `Self`, and it
>   can be used afterwards. The result derives from `x` (@mutation). In any
>   other module the update is `BONE-AUTHORITY-002`, as a literal is (@capabilities).
>   Decided by the owner on 2026-12-19.

**3.2 `@mutation`,** the list of sources: after "a wrapper has the sources of
the capability it is built from (@wrappers);" insert "`x with { … }` on a
capability has the sources of `x`;".

**3.3 Codes.** `BONE-TYPE-011` (both tables): "… or that holds a capability
or a function, unless it is itself a capability (@record-update)".
`BONE-AUTHORITY-002` already covers the update (section 1).

Stage 3 syntax; `Payments` is the interface of the design's example (a):

```bone
module refunds

public capability Refunds from payments: capability Payments {
    limit: Int64,

    function narrow(at_most: Int64) -> capability Refunds
    authority { result derives_from Self }
    effects { pure }
    ensures { result.limit <= limit }
    {
        return Self with { limit = min(at_most, limit) }
    }
}
```

## 4. Stage 2: `Authority`

Decided (3.4): `Authority` is a prelude capability with one operation,
`share`; "It grants no host operation, so `bone run` needs no flag (open
question 6), and a Wasm host needs no import: the module mints the root at
entry and implements `share`. `Authority` cannot be implemented in Bone
(`capability X: Authority` is `BONE-AUTHORITY-003`)." Question 7: "a test
parameter `test "…" (root: capability Authority) { … }` that `bone test`
supplies".

**4.1 `@capabilities`, the interface.** Replace "A capability whose
operations have no bodies is an _interface_." with:

> A capability that has no source, implements no interface and whose
> operations have no bodies is an _interface_.

This is what the compiler does today (`is_interface` in
`compiler/type_rules.bone`): a wrapper with no operation, the shape of a
logical permission, is no interface.

**4.2 `@capabilities`, where authority comes from.** Replace "Authority comes
into a program only through the entry point: the host supplies a capability
for each of its capability parameters." with:

> Authority comes into a program only through the entry point, where the
> host supplies a capability for each of its capability parameters, and
> through a test's parameter (@tests).

**4.3 `@capabilities`, the program's authority.** After the paragraph of 2.1,
insert:

> *`Authority`.* The prelude's `Authority` (@prelude) is the program's own
> authority, for capabilities that have no counterpart in the host. It
> grants no host operation. An entry point may take one, which the host
> supplies with no option (@host), and so may a test (@tests). Its one
> operation, `share`, returns another `Authority` that derives from its
> receiver, so a function can give one away and keep its own. A
> capability whose source is an `Authority` is a _logical permission_:
> holding it is what a function needs, as a parameter shows, and since it
> is built only in its module from an `Authority`, every one derives from
> what the entry point or a test received. No capability implements
> `Authority`: one that names it after its colon is `BONE-AUTHORITY-003`.
> Decided by the owner on 2026-12-19.

Then the listing:

```bone
module approval

public capability Approver from root: capability Authority {}

public function appoint(root: borrow capability Authority) -> capability Approver
authority { result derives_from root }
effects { pure }
{
    return Approver { root = root.share() }
}

public function approve(approver: borrow capability Approver, cents: Int64) -> Bool effects { pure } {
    return cents > 0
}

test "an approver approves" (root: capability Authority) {
    let approver = appoint(root)
    approve(approver, 5)
}
```

Caption: "A logical permission. Only `approval` builds an `Approver`, and only
from an `Authority`; `approve` is callable only by a holder." The listing
checks today with a stand-in for `Authority`, except the test's parameter.

**4.4 `@host`.** In "The standard prelude declares `Console`, `ErrorConsole`,
`Configuration`, `ReadDirectory` and `Directory` with exactly these
operations", add `Authority`; replace "one of those five prelude
capabilities" with "one of those six prelude capabilities". After the row of
`read_only`, add:

| Operation | Behavior |
| --- | --- |
| `Authority.share() -> capability Authority` \ `effects { pure }` | Another `Authority`. The module implements it; the host serves no operation of `Authority` and supplies one to every parameter that takes it. |

The `BONE-RUN-003` message names the six.

**4.5 `@wasm`.** Replace "`bone build` refuses an entry point that takes a
capability other than `Console`, `ErrorConsole`, `Configuration`,
`ReadDirectory` and `Directory`;" with the same list ending "`Directory` and
`Authority`;". In the bullet *Capabilities*, after its first sentence,
insert:

> An `Authority` holds the handle the host gave for it, or none when the
> module of tests made it for a test; `share` is compiled into the module,
> never imported.

`docs/wasm-backend.md` (Calling the entry, the description's kind 11) adds
`Authority` to its lists; question 7 keeps the module interface at version 3.

**4.6 `@prelude`.** In "The prelude declares …", after "the directory
capabilities `ReadDirectory` and `Directory` … (@host-files)," insert "the
program's `Authority` (@capabilities),". In the listing of
`prelude/prelude.bone`, after the declaration of `Directory`:

```bone
/// The program's own authority, for capabilities with no host counterpart.
public capability Authority {
    /// Another Authority with the same authority, so one can be given away.
    function share() -> capability Authority
    authority { result derives_from Self }
    effects { pure }
}
```

**4.7 `@tests`.** Replace "Tests are private, take no parameters, and have
their effects inferred." with:

> Tests are private and have their effects inferred. A test takes no
> parameter or one, `test "label" (root: capability Authority) expression`,
> which `bone test` supplies with a new `Authority` for each test
> (@capabilities). A parameter of another capability type is
> `BONE-TYPE-044`; a mode, a second parameter or a data type is
> `BONE-PARSE-001`.

Replace "Tests receive no capabilities." with:

> Tests receive no other capability: a test that needs one of the host's
> uses an implementation of its interface written in Bone (@interfaces).

**4.8 Grammar.** Replace `test := "test" TEXT expression` with:

```text
test            := "test" TEXT ("(" NAME ":" "capability" NAME ")")? expression
```

**4.9 Guarantees.** Replace the first bullet with:

> - Code cannot perform a host operation without holding the capability for
>   it, and every capability that holds authority derives from what the
>   entry point or a test received: a host capability or an `Authority`.

**4.10 Status table:** "`Authority`; logical permissions; a test's
`Authority` parameter", Implemented when built. **Changes:** "The prelude
declares `Authority`, which an entry point and a test may take
(@capabilities)."

**4.11 Diagnostics.**

- `BONE-AUTHORITY-003`, at the name after the colon: `no capability
  implements Authority; every Authority comes from the entry point or a
  test`.
- `BONE-TYPE-044`, at the parameter's type: `a test takes only capability
  Authority, not capability Console`.

A capability that names `Authority` is not checked for conformance
(`BONE-TYPE-023`), so `-003` is its one error.

```bone
module rejected

capability Forged: Authority {
    function share() -> capability Authority
    authority { result derives_from Self }
    effects { pure }
    {
        return Forged {}
    }
}

test "consoles are not given" (console: capability Console) true
```

```text
rejected.bone:3:20: error[BONE-AUTHORITY-003]: no capability implements Authority; every Authority comes from the entry point or a test
rejected.bone:12:41: error[BONE-TYPE-044]: a test takes only capability Authority, not capability Console
```

## 5. Questions for the owner

1. **A function that returns a capability without an `authority` clause.**
   `@wrappers` says such a function "states where it comes from with
   `authority { result derives_from p }`", but the compiler accepts one
   without the clause, gives its result unknown sources, and then rejects an
   operation called on that result (`BONE-TYPE-015`, "capability operation
   receiver has no known parameter authority", a rule the specification
   does not state). So the fix question 5 assumes, "a fake comes from a
   function of its module", does not work today for a capability built from
   nothing. Options: (a) no clause means the result derives from nothing:
   the checker verifies the returned value has no sources
   (`BONE-AUTHORITY-001` otherwise) and a call's result has none, so its
   operations can be called; (b) a clause is required, with a new form
   `authority { result derives_from nothing }`; (c) leave it. *Recommend*
   (a), stated in `@wrappers` and `@mutation` with stage 1, together with
   the receiver rule the compiler enforces today. It is compact and the
   signature still tells the truth: no clause, no authority. It breaks the
   accepted programs that return a parameter's capability without the clause
   (section 6.2).
2. **An interface built in another module.** `BONE-TYPE-015` alone (it can be
   built nowhere), or also `BONE-AUTHORITY-002`? *Recommend* `BONE-TYPE-015`
   alone; `BONE-AUTHORITY-002` is for a capability that its own module could
   build.
3. **What else a literal reports with `BONE-AUTHORITY-002`.** *Recommend*:
   nothing more about the literal itself (source, its type, how many); the
   field values are still checked as expressions, and the literal has the
   capability's type, so nothing after it cascades.
4. **Where breaking changes of v0.2 are recorded.** The chapter "Changes since
   the Sol specification v0.3" describes v0.1. Options: (a) a new chapter
   "Changes since v0.1"; (b) more lines under "Changed". *Recommend* (a),
   opened by stage 1.
5. **The word "root".** `@host` calls a `Directory` or `ReadDirectory`
   parameter a _root_; the design calls `Authority` "the root". *Recommend*
   that the specification never calls an `Authority` a root and says "an
   `Authority`"; the design keeps its wording.
6. **The test parameter's form.** Options: (a) none or one, by value, of type
   `capability Authority`, as 4.7; (b) any number of them; (c) any
   capability whose interface a Bone implementation could fill. *Recommend*
   (a): one is enough, since `share` makes more.
7. **The module interface.** No import is added and both hosts already pass a
   handle per capability parameter, so an older host runs a module whose
   entry takes `Authority`. Options: (a) version 3 lists `Authority` among the
   capabilities an entry point may take, as `ErrorConsole` was added to
   version 1 without a new version; (b) version 4. *Recommend* (a).
8. **Two `Authority` parameters on one entry point.** Allowed, each supplied,
   as two `Console` parameters are today; or an error. *Recommend*
   allowed.

Settled without a question: a program's own capability named `Authority`
hides the prelude's and is never supplied (`@host`: "A program that
declares its own capability with one of these names hides the prelude's");
`BONE-AUTHORITY-002` is in the types phase, like `-001`, so a package that
has one reports no boundary errors (`@diagnostics`, Phases).

## 6. Impact on existing code, measured

**6.1 The minting rule.** A throwaway check in `capability_construction`
(not committed), built with `bone build compiler` and run with `--check`
on every directory that holds a `.bone` file and on every package root
(909 runs): **7 literals in 5 files of 3 fixtures**, all in `tests/`.
`compiler/`, `prelude/`, `examples/`, `experiments/` and the specification's
44 listings: none. A text scan found none either in the `experiments/`
directories that do not resolve on their own (the `contract-review` and
`contract-view-pilot` fragments). Bone in `.py`, `.cmake` and `case.json`
fixtures is one file per program, which this rule cannot break. The
specification's `restrict` builds `ReadOnlyFiles` in its own module.

Because `BONE-AUTHORITY-002` is a types error, the two boundary fixtures
would lose every boundary error they test; each fix keeps its expected
output.

| Place | Literal | Fix |
| --- | --- | --- |
| `tests/programs/boundary_allowed/src/app.bone:16` | `Key {}` (`vault`) | `vault` gains `public function key() -> capability Key`; `app` calls it. Needs question 1 (a), or `measure(key())` |
| `tests/programs/boundary_allowed/src/ui.bone:14` | `Shelf {}` (`vault`) | `vault.shelf()` |
| `tests/programs/boundary_places_rejected/src/app.bone:15` | `Disk {}` (`vault`) | `vault.disk()`; `BONE-BOUNDARY-002` stays at `keep(disk)` |
| `tests/programs/boundary_places_rejected/src/app.bone:21` | `Plain {}` (`vault`) | `vault.plain()` |
| `tests/programs/boundary_places_rejected/src/ui.bone:14` | `Logger { sink = console }` (`tools.log`) | `tools.log` gains `wrap(console)`; `ui::build` still holds `Console` at its parameter, so the expected error stays at 12:23 |
| `tests/diff_cli/reach/old/app/main.bone:47`, `new/…:48` | `Clock {}` (`reach.shapes`) | `shapes.bone` gains `clock()` in both versions; needs question 1 (a); rerun `expected/reach.txt`, `full*.txt` |

New functions go at the end of the declaring files, so no expected line
moves. One more literal, `Directory {}` in
`tests/programs/types_capabilities_rejected/main.bone:105`, stays
`BONE-TYPE-015` under question 2.

**6.2 Question 1 (a).** A text scan finds 24 functions that return a
capability without an `authority` clause, all in `tests/programs/`. Those
that return a parameter's capability are accepted today and would need a
clause: five in `lowering_accepted/main.bone` (`make_wrapper`, `scope`,
`terminating_join`, `checked_token`, `terminated_move`). The others build
from nothing (`mint` in three boundary fixtures) or are in rejected programs
whose expected output is to be rerun (`authority_rejected`,
`types_capabilities_rejected`, `lowering_rejected`, `names_rejected`,
`syntax_contracts`, `session_capability_interfaces`, `boundary_holding_rejected`).

**6.3 `Authority`.** No program declares a capability named `Authority`.
`compiler/ir.bone` declares an enum `Authority`, which hides the prelude's in
`lower.bone` and `lower_body.bone`; nothing breaks, but it is renamed before
`compiler/` takes an `Authority`. `tests/programs/types_records_rejected` and
`syntax_declarations` declare other things named `Authority`, which hide the
prelude's as before.

## 7. How `compiler/` will use it

Today `compiler/bone.package` confines the host's capabilities to eight
modules, most of which hold `ReadDirectory` and `PackagePaths` only to pass
them to `load`, and the output protocol (`@@` sections, and the `@@ write`,
`create`, `remove` and `commit` records that the host carries out as file
changes) is built in six: `main`, `report`, `tools`, `wasm_build`, `patch`
and `merge`.

| Part | With | Stage | What a reviewer gains |
| --- | --- | --- | --- |
| Output | A wrapper of `Console`, declared in one new module, with one operation per kind of section. `confine Console to main, output`; `report`, `tools`, `wasm_build` hold the wrapper. | 1 | The framing the host reads is written in one module; no other code can make a section. |
| File changes | A logical permission `FileChanges` minted in `main` for `--patch` and `--merge`; the wrapper's operation that writes a change record takes it. `confine compiler::FileChanges to main, tools, patch, merge`. | 2 | "Which code can make the host change files" is one manifest line, not a reading of pure functions' text. |
| Embedded build | A logical permission `HostOnlyEntry`, minted in `main` for `--build-embedded`, replaces the `Bool` that `wasm_build.bone` passes to lift `BONE-RUN-003`. Confined to `main`, `wasm_build`, `wasm_emit`. | 2 | Only named code can emit a module whose entry takes `PackagePaths` or `ProbeModules`. |
| Loader | A wrapper of `ReadDirectory` declared in `load.bone` with the package directories as data; each read `requires` its path is under one; the loader narrows it as it resolves each dependency. `confine ReadDirectory, host::PackagePaths to main, load`. | 3 | The compiler reads only package directories and the prelude, though the embedded host gives it `/`. Not built, decided by the owner on 2026-12-24: a wrapper has one source, `prelude` and `package_paths` still reach `load` from six modules, and the dependency directories are known only after `load` reads the manifests, so it could narrow nothing. It waits until a wrapper can carry more than one capability ([internal-authority-spec-3-5.md](internal-authority-spec-3-5.md), section 7). Instead, done on 2026-12-25, the loader reads each package's files through the host's `subdirectory` of that package's directory ([internal-authority-spec-4-6-7.md](internal-authority-spec-4-6-7.md), section 12). |
| Module output | A wrapper of `Directory`, declared in one new module, whose one operation writes a `.wasm` file at the top of `out`. `confine Directory to main, module_out`; `wasm_build` holds the wrapper. | 1 | The build cannot write anything else. |
| Probes | A wrapper of `ProbeModule` that carries `CallLimits` as data, `call` requiring limits within them (stage 3); then `trials` and `probe_inputs` take a function that runs one probe, written in `evidence`, instead of the module (stage 6). | 3, 6 | Code that runs generated modules is `tools`, `evidence` and `behavior`, with limits a narrowing states. |
| Callbacks | Helpers in `report.bone` that take the output's operation as a callback. | 5 | Fewer capability parameters threaded through helpers. |

Each row needs a seed update before `compiler/` uses its stage, and the
entry points of both `compiler/main.bone` and `compiler/embedded/main.bone`
take an `Authority` from stage 2 on.
