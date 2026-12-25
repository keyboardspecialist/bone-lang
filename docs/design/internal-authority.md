# Design: internal authority

Status: decided by the owner on 2026-12-19: decisions A to D below, and every
recommendation in section 11, including the rule that a capability is built
and copied only in the module that declares it. Boundaries (section 6) and
`Authority` (stage 2) are built; the rest is staged in section 10. Every
stage, 0 to 7, is built (2026-12-25), with the specification text of
[internal-authority-spec.md](internal-authority-spec.md),
[internal-authority-spec-3-5.md](internal-authority-spec-3-5.md) and
[internal-authority-spec-4-6-7.md](internal-authority-spec-4-6-7.md), and
`compiler/` uses them: its loader reads each package's files through the
host's `subdirectory` of that package's directory (section 12 of that
document; done 2026-12-25). Not built: the rows "Output", "File changes"
and "Module output" of section 7 of
[internal-authority-spec.md](internal-authority-spec.md). Left for later:
wrappers of several sources
(its question 11.1, a row of `@later`), and whether a contract may move a
capability (its section 11).

Changed on 2026-12-23, nothing else: section 10 is rewritten for the code
after v0.1, which has one front end and one back end, and moves `with` on
capabilities (3.3) to the stage that adds data to capabilities, since before
it a capability has no data field to name.

The aim is the project's thesis: a reviewer reads signatures and the manifest,
not bodies, to know who can refund, approve or write files, and a change that
spreads authority shows up in `bone diff` as a contract delta.

## 1. Decisions taken (owner, 2026-12-19)

- **A. Origin.** Capabilities are declared in any module; every value derives
  from what the entry point received. Narrowing a host capability derives
  from it, as a wrapper does. Logical permissions derive from a root
  `Authority` the entry point may take, and are minted only in their
  declaring module, while holding `Authority` or something derived from it.
- **B. Boundaries** on which parts of the source may hold which capabilities
  live in `bone.package`, by module or directory. Source edits cannot widen
  them; the checker enforces them; `bone diff` and `bone merge` report them.
- **C. Narrowing** is an ordinary operation whose `ensures` says the result is
  no stronger, checked at run time; `bone diff` reports it getting weaker.
- **D. Timing.** Boundaries are built now; the rest after the bootstrap.

## 2. Worked examples

The four examples share one package, `shop`, whose entry module is `app`.

**(a) Refunds per account, with a limit.** The embedding host supplies a
`Payments` interface, declared in the package's module `payments`.
`billing.refunds` declares `Refunds`, a wrapper of `Payments` carrying data:

```bone
module billing.refunds

use payments.Payments

public capability Refunds from payments: capability Payments {
    account: Option<Text>,       // the one account, or none for any
    limit: Int64,                // the most one refund may return, in cents

    function refund(to: Text, cents: Int64) -> ()
    effects { payments.refund<Self> }
    requires { cents > 0 && cents <= limit && (account == Option.none || account == Option.some(to)) }
    {
        payments.refund(to, cents)
    }

    function narrow(to: Text, at_most: Int64) -> capability Refunds
    authority { result derives_from Self }
    effects { pure }
    requires { account == Option.none || account == Option.some(to) }
    ensures { result.account == Option.some(to) && result.limit <= limit }
    {
        return Self with { account = Option.some(to), limit = min(at_most, limit) }
    }
}

public function grant(payments: capability Payments, limit: Int64) -> capability Refunds
authority { result derives_from payments }
effects { pure }
ensures { result.account == Option.none && result.limit == limit }
{
    return Refunds { payments = payments, account = Option.none, limit = limit }
}
```

`app` calls `grant` once and, per request, passes `refunds.narrow(request.account,
request.cents)` to `web.refunds::handle`. The handler's signature,
`handle(refunds: capability Refunds, …)`, says it can refund; `narrow`'s
`ensures` says how much. Only `billing.refunds` can build a `Refunds` (rule
3.2), and only it can copy one, with `Self with { … }` (rule 3.3).

**(b) A logger confined to one module.** Today's language plus two lines:

```bone
module app.logging

public capability AuditLog from errors: capability ErrorConsole {
    function log(line: Text) -> () effects { error_console.write<Self> } {
        errors.write("audit: " + line + "\n")
    }
}
```

```text
confine ErrorConsole to app, app.logging
confine app.logging::AuditLog to app, billing.audit
```

Only `billing.audit` and the entry module, which passes it on, may hold an
`AuditLog`; a function in `billing.refunds` that takes one is
`BONE-BOUNDARY-001`.

**(c) A request handler given a narrowed directory.** Host narrowing exists
already (`subdirectory`, `read_only`); the boundary makes it the only way in:

```bone
// in app, the entry module, holding uploads: capability Directory
let mine = try uploads.subdirectory(user)
serve(mine.read_only(), request)   // web.files::serve
```

```text
confine Directory to app
deny Directory, ReadDirectory in ui.*
```

`web.files` may hold a `ReadDirectory`, never a `Directory`; `ui` holds
neither.

**(d) A logical permission minted from `Authority`.**

```bone
module billing.approval

public capability ApproveInvoices from root: capability Authority {
    approver: Text,
    limit: Int64,
}

public function appoint(root: borrow capability Authority, approver: Text, limit: Int64)
    -> capability ApproveInvoices
authority { result derives_from root }
effects { pure }
ensures { result.approver == approver && result.limit == limit }
{
    return ApproveInvoices { root = root.share(), approver = approver, limit = limit }
}
```

```bone
module billing.invoices

// Contract view, body omitted. Holding the permission is the gate; no effect.
public function approve(permission: borrow capability ApproveInvoices, invoice: Invoice) -> Invoice
effects { pure }
requires { invoice.cents <= permission.limit }
ensures { result.approved_by == Option.some(permission.approver) }
```

```text
confine Authority to app, app.wiring, billing.approval
confine billing.approval::ApproveInvoices to app.wiring, billing.invoices
```

`app` takes `root: capability Authority` from the host and passes it, borrowed,
to `app.wiring`, which appoints approvers by passing it on, borrowed, to
`billing.approval::appoint`. `appoint` takes the `Authority`, so
`billing.approval` holds it and its line names that module too (corrected on
2026-12-25: without it the example is `BONE-BOUNDARY-001`).

## 3. Program-defined capabilities

**3.1 Declaring.** Unchanged syntax: `capability C { … }`, with `: I` for an
interface and `from s: capability S` for a source. A capability with a source
or with fields (section 4) is not an interface, even with no operations, so
`ApproveInvoices` above is a wrapper of `Authority` with no operations.

**3.2 Minting.** A capability literal `C { … }` is allowed only in the module
that declares `C` (`BONE-AUTHORITY-002`); other modules call a function of it,
whose `authority` clause shows the derivation. The literal takes its source by
value, as now; without a source it holds no authority (`FixedClock {}`). So
minting a logical capability is building a wrapper whose source is an
`Authority` or derives from one.

**3.3 Copying in the declaring module.** `x with { f = e, … }` on a capability
builds a new value of the same type with the same source and the named fields
changed. It is allowed only in the declaring module, names data fields only,
and `x` may be borrowed: the result derives from `x`. It does in Bone what the
host's `subdirectory` does, a second value while keeping the first. It lifts
`BONE-TYPE-011` for exactly this case.

**3.4 The root `Authority`.** A prelude host capability:

```bone
/// The program's own authority, for capabilities with no host counterpart.
public capability Authority {
    /// Another root with the same authority, so one can be given away.
    function share() -> capability Authority
    authority { result derives_from Self }
    effects { pure }
}
```

The host supplies it to an entry-point parameter of type `capability Authority`
(sixth recognized prelude capability, @host). It grants no host operation, so
`bone run` needs no flag (open question 6), and a Wasm host needs no import:
the module mints the root at entry and implements `share`. `Authority` cannot
be implemented in Bone (`capability X: Authority` is `BONE-AUTHORITY-003`), so
every `Authority` value is the host's or derives from it.

**3.5 `authority { result derives_from p }`** is unchanged. Origins gain: a
literal derives from its source, `x with { … }` from `x`, `share()` from its
receiver; a field read is data.

## 4. Capabilities that carry data

- **Fields** are declared before the operations, like a record's, and hold
  data only: no capability, bound operation or function that captures one
  (`BONE-TYPE-042`). The source stays separate (`from`).
- **Immutable.** A field is set by the literal or by `with` (3.3), only in
  the declaring module. Assigning one is `BONE-TYPE-025`.
- **Visible.** Code that can see the capability's type reads its fields,
  `refunds.limit`, through any mode; a read copies data and moves nothing, as
  for a record holding a capability (@value-semantics). Contracts in other
  modules need this (`invoice.cents <= permission.limit`). Inside an
  operation, fields are in scope by name, as the source is; a parameter with a
  field's name is `BONE-RESOLVE-016` (proposed; open question 8).
- **Equality.** A capability has no equality, as now; its fields do.
- **Interfaces have no fields** (`BONE-PARSE-019`). An interface that needs a
  value declares an operation for it (open question 9).
- **`bone contracts`** shows source, fields and operations with contracts.

## 5. Narrowing

A *narrowing* is a function or operation with `authority { result derives_from
p }` whose result has the type of `p`, or a wrapper of it. Its `ensures` states
how the result relates to `p`: fields no larger (`result.limit <= limit`),
equal or a subset where they must not grow (`result.account ==
Option.some(to)`, with `requires` saying `to` was allowed). Nothing else is
special:

- It is checked on every call; a narrowing that widens stops the program
  with `BONE-RUNTIME-ENSURE-VIOLATION`.
- *Wrappers.* Wrapping is the other way to narrow: fewer operations instead of
  smaller data. A wrapper of a narrowed value narrows further; `bone contracts
  --authority` (section 8) shows the chain.
- *Interfaces.* A narrowing declared in an interface binds every
  implementation (@interfaces), stated through pure operations, since
  interfaces have no fields.
- *Contracts on operations* enforce the data at the point of use: `refund`
  `requires { cents <= limit }`. Narrowing makes the limit smaller; the
  operation's `requires` makes it matter.
- `bone diff` reports a narrowing whose `ensures` lost or reworded a clause as
  `authority: narrowing guarantees less`, and `bone contracts --stats` names a
  narrowing with data fields and no `ensures` (`narrowing states nothing`).

## 6. Boundaries (built now)

### 6.1 Manifest syntax

Two new kinds of line in `bone.package`, beside `dependency`:

```text
confine Authority to app, app.wiring
confine billing.refunds::Refunds, payments::Payments to app, billing.refunds, web.refunds
deny Directory, ReadDirectory in ui.*
deny Directory in "src/ui"
```

```text
line         := dependency | confine | deny
confine      := "confine" capabilities "to" places
deny         := "deny" capabilities "in" places
capabilities := capability ("," capability)*
capability   := NAME                    (a prelude capability: Console, …, Authority)
              | module "::" NAME        (a capability declared in that module)
places       := place ("," place)*
place        := module                  (exactly that module)
              | module ".*"             (that module and every module below it)
              | TEXT                    (every file under that directory)
```

`module` is a dotted path as in `use`: its first segment may be a direct
dependency's name (`ledger.book::Entry`, `ledger.*`). A directory, in
double quotes, is relative to the manifest, inside the package (no `..`, not
absolute). Lines may come in any order; blank lines are allowed; nothing
else, as now.

### 6.2 Meaning

- `confine C to P`: a declaration may hold `C` only if it lies in one of `P`.
  Several `confine` lines for one `C` allow the union of their places.
- `deny C in P`: no declaration in `P` may hold `C`. A `deny` wins over a
  `confine`.
- A capability no line names may be held anywhere, as today.
- The module that declares `C` may always hold it, since only it can build
  one; a `deny` that covers it is `BONE-BOUNDARY-005`.
- A declaration *lies in* a module place when its module matches, and in a
  directory place when its file is under the directory. A module that spans
  files in two directories is matched file by file.
- **Scope.** A manifest's lines govern its own package and every package it
  depends on, directly or not. Places it cannot name are never allowed, so
  `confine Authority to app` keeps every dependency away from `Authority`. A
  dependency's lines never govern the packages that depend on it. Where two
  manifests both govern a declaration, both must allow it.
- The prelude is governed by no manifest.

### 6.3 What "hold" means

A declaration (function, operation, method, test; a lambda counts as the
declaration it is written in) *holds* `C` when `C` occurs in the type of any
of these:

- a parameter, in any mode (`borrow`, `inout`, by value), including the
  entry point's host-supplied ones;
- its result;
- a local, however bound (`let`, `var`, pattern positions written `_`);
- any expression in its body or contracts: a call result, a field read, a
  capability literal, an argument passed onward (`f(g())` holds what `g`
  returns), the receiver of an operation call;
- for a capability declaration, its source: `capability W from s: capability
  C` holds `C`, at the `from` clause, so its operations do too.

`C` *occurs in* a type when the type is `capability C`, a bound operation of a
`C` value, or a record, enum, tuple or distinct type with a field or payload
in which `C` occurs (a capability inside a record counts). Type parameters
range over data, so generics hide nothing. Interfaces' operation signatures
and type declarations hold nothing themselves: the code that handles their
values does.

**Wrappers count by their own type.** Holding a `ReadOnlyFiles` is not holding
the `Files` inside it. The wrapper's module holds `Files` (its `from` clause,
its literal, its operations), so the boundary on `Files` decides where
wrappers of it may be written, and the boundary on the wrapper decides where
it may go. This is what makes a wrapper useful across a boundary.

**Interfaces count by the type held,** with one rule against laundering: an
expression of a capability type `C` used where `capability I` is expected
(`C` implements `I`) is `BONE-BOUNDARY-002` unless every place of the program
allowed to hold `I` is allowed to hold `C`. An unconfined `C` passes always.

### 6.4 Diagnostics

| Code | When | Located at |
| --- | --- | --- |
| `BONE-BOUNDARY-001` | A declaration holds a capability its place may not hold | First occurrence in the declaration, in source order; the manifest line as secondary location |
| `BONE-BOUNDARY-002` | A confined capability passed as an interface held in more places | The expression; the manifest line |
| `BONE-BOUNDARY-003` | A manifest line names no capability: unknown name, not a capability, a bare name that is not a prelude capability, an unknown dependency | The manifest line and column |
| `BONE-BOUNDARY-004` | A place matches no module or directory of the packages the manifest governs | The manifest line and column |
| `BONE-BOUNDARY-005` | A `deny` covers the module that declares the capability | The manifest line |

One `001` per declaration, capability and line. Messages name the rule:
`function web.files::serve holds capability Directory, which bone.package:3
confines to app`; `… which bone.package:4 denies in ui.*`. A malformed line
(`confine` with no `to`, an empty list, `..` or an absolute directory) stops
the load as a malformed `dependency` line does now. With
`--diagnostic-format=json` the manifest locations are ordinary locations in
the file `bone.package`.

### 6.5 Tools

- **`bone contracts`** prints the governing boundary lines first, as `//`
  comments, then the view.
- **`bone diff`** compares the two manifests. An entry `changed manifest
  bone.package` lists `boundary added:` and `boundary removed:` lines, then,
  per capability, whether it is *widened* (allowed in a module or file of
  either version where it was not) or *narrowed*, naming the places, judged on
  the modules and files of both versions, so reordering or rewriting lines
  with the same meaning reports nothing. Each declaration gains a facet
  `holds added:` / `holds removed:` comparing what it holds; a declaration
  that moved (`name was:`) and holds a capability lists `holds:` so the
  reviewer sees authority move. The summary's `authority:` line counts these
  and gets `boundaries: widened for Directory (web.upload)`.
- **`bone patch`** cannot change the manifest, and a patch whose result breaks
  a boundary is rejected like any package that does not check.
- **`bone merge`** checks the merged package against ours' boundaries, so a
  violation is a semantic conflict reported like the others. A boundary
  change on either side relative to base is reported; one on theirs only is a
  conflict (manifests are not merged; open question 12). `bone merge-file`
  cannot see manifests; the check after a git merge enforces them.

### 6.6 Tests

C unit and CLI tests (`tests/packages`, `diff_cli`, `merge_cli`), each also
through the Bone front end (`tests/compiler_front_end.py`):

1. Parsing: each line form; each malformed form. `003` for each bad name,
   `004` for a module and a directory place, `005`.
2. `001` for: a by-value, `borrow` and `inout` parameter; a result; a `let`
   from a call in a function with no capability parameter; `f(g())`; a record
   and a tuple holding the capability; a bound operation as a value; a test; a
   lambda's body; an entry point outside the boundary.
3. Wrappers: holding one outside its source's places is fine; one declared
   outside them is `001` at `from`. Interfaces: `002`, and none when the
   interface is confined as tightly. The declaring module needs no line.
4. `confine` union; `deny` over `confine`; `.*`; a module in two directories.
   The root confining `Console` catches a transitive dependency; a
   dependency's line does not bind the root.
5. `bone diff` widened, narrowed, reordered (nothing), `holds added`, a moved
   declaration; `bone merge` both cases; `bone patch` rejected; the
   `bone contracts` header; JSON locations in `bone.package`.
6. A corpus program with boundaries runs identically in both back ends.

## 7. Callbacks and lambdas that use capabilities

**Effect-row parameter.** `<effects E>` may carry capability effects. At a call
`E` is inferred in the caller's terms (`console.write<console>`), so the
caller's row shows them; inside the callee `E` stays opaque. Nothing else
about rows changes.

**Capture.** A lambda may capture a capability, a bound operation or a value
holding one. Capture *moves* it into the lambda, as `let copy = name` would,
so `BONE-OWNERSHIP-001` applies to later uses. The lambda's row names the
captured capability's effects in the creating function's terms, and the
lambda value is move-only, like a bound operation: it can be passed by value
(moved), `borrow`ed or held in a local, but not copied. Calling it through a
local or a `borrow` parameter does not move it (open question 10). It may be
returned when the function states `authority { result derives_from p }`, with
the result type's row naming `p`; it cannot be stored in a record or enum
field, whose type cannot name a local (open question 11).

**Boundaries.** A lambda is held where it is written. A callee that receives
it holds a function value, not the capability: the authority it can use is
the code the holder wrote, as with a wrapper.

**Recursion.** No new rule. A capturing lambda is a call-graph node with its
own body's edges; calling an operation with a body on a captured capability
is an edge to it; a bound operation taken as a value counts as naming the
operation. An open callback with capability effects is still placed where it
is chosen. "Names known to hold a lambda" now includes a name a lambda was
moved into. A lambda never satisfies the parts-of-a-parameter rule, and a
wrapper's source stays a strict part of `Self`.

## 8. Tooling

- **`bone contracts --authority`** prints, per capability: its declaring
  module and source, the functions that mint or narrow it with their
  `ensures`, the places the manifest allows and the modules that hold it:
  "who can reach refunds", without bodies.
- **`bone diff`** reports capability parameters added or removed (existing),
  `holds added:`/`holds removed:`, a holding declaration that moved module,
  a boundary widened or narrowed (6.5), a narrowing whose `ensures` got
  weaker (5), and a new minting function. All feed the `authority:` summary.

## 9. What the capability model guarantees (rewritten)

- Code cannot perform a host operation without holding the capability for it,
  and every capability value derives from what the entry point received:
  a host capability, or the root `Authority`.
- A program-defined capability is built and copied only in the module that
  declares it, from a value of its source type. Importing a capability grants
  its name, not the power to build one.
- No declaration outside a capability's boundary holds it. This is checked by
  the compiler, for every path through the program, not by running it.
- Every public signature shows the effects a call may have, the capability
  each is performed on, and what a returned capability derives from.
- Contracts, including narrowings and contracts on capability operations, are
  checked on every call.

It does not promise:

- That code outside a boundary cannot *cause* the capability's operations to
  run. A holder may expose them through a wrapper, an interface or a callback;
  the boundary makes the holder's code the place to review.
- More about data on a capability than its contracts state. A narrowing with
  no `ensures` narrows nothing that is checked.
- Cumulative limits. Capabilities are immutable, so a limit holds per call; a
  budget across calls is state, for the host (open question 14).
- Anything about a permission typed as an interface: any capability can
  implement one. A permission meant to be unforgeable is a concrete capability
  with a source.

## 10. Staging

Rewritten on 2026-12-23 for the code after v0.1: one front end and one back
end, both in `compiler/`; the only C is the host in `src/`; `host/bone.mjs`
is a host, not a reference. The specification text of stages 1 and 2 is in
[internal-authority-spec.md](internal-authority-spec.md), with the measured
impact and how `compiler/` will use each stage.

Each stage: specification text approved by the owner; built in `compiler/`;
corpus programs in `tests/programs/`, which `bone` runs and
`tests/programs/js_host.py` runs again through `host/bone.mjs`. `compiler/`
uses a stage's feature only after a seed update (`scripts/update-seed.sh`).

| # | Stage | After | In parallel with |
| --- | --- | --- | --- |
| 0 | Boundaries (6) | | built |
| 1 | Minting in the declaring module (3.2) | | built |
| 2 | `Authority` and test parameters (3.4, question 7) | | built |
| 3 | Data on capabilities, `with`, `Self` as a value (3.3, 4, questions 8, 9) | 1 | built |
| 4 | Narrowing in the tools (5) | 3 | built |
| 5 | Row parameter carrying capability effects (7) | | built |
| 6 | Lambdas capturing capabilities (7, questions 10, 11) | 5 | built |
| 7 | `bone contracts --authority`, guarantees (8, 9) | 3, 4 | built |

1. **Minting in the declaring module** (3.2). Built on 2026-12-23, with
   question 1 (a) of that document: a function that returns a capability
   without an `authority` clause returns one that derives from nothing.
   Specification: `@capabilities`,
   `@wrappers`, one clause of `@boundaries`, the guarantees, the codes
   (`BONE-AUTHORITY-002`). Code: one check in `capability_construction` in
   `type_calls.bone`. Host, tools: none. Tests: a new rejected package in
   `tests/programs/`; three fixtures move their literals into the declaring
   module (`boundary_allowed`, `boundary_places_rejected`,
   `tests/diff_cli/reach`). `compiler/`, `prelude/`, `examples/`,
   `experiments/` and the specification's listings need no change: the
   `restrict` listing that question 5 names builds `ReadOnlyFiles` in its
   own module `files`. A capability built from nothing is usable from a
   function of its module since question 1 (a) of that document is built.
   Size: about 20 lines of compiler, 150 of tests. Risk: low. `compiler/` gains: a wrapper it declares, such as one over its
   output, can be built only in its module, so the manifest line that
   confines the wrapper names every place that can make one.
2. **`Authority`** (3.4) and a test's `Authority` parameter (question 7).
   Built on 2026-12-23, with the host unchanged; `compiler/` uses it after a
   seed update. Specification: `@capabilities` (an interface has no source; the
   `Authority` paragraph), `@host`, `@wasm`, `@prelude`, `@tests`, the grammar,
   the codes (`BONE-AUTHORITY-003`, `BONE-TYPE-044`). Code: `prelude/prelude.bone`;
   `typecheck.bone` (no implementation of `Authority`, the test parameter's
   type); `syntax.bone`, `parse_declarations.bone`, `resolver.bone`,
   `resolve_bodies.bone`, `format.bone` (the test parameter); `lower.bone`,
   `wasm_emit_tests.bone` (a test's export makes the `Authority` it passes);
   `wasm_emit.bone` (`host_capability`, the `BONE-RUN-003` message, and the
   dispatch unit of `share`, compiled into the module and never imported). `ir.bone`'s enum `Authority` is renamed, so `compiler/`
   can name the prelude's. Host: none expected; `src/` and `host/bone.mjs`
   already pass one handle per capability parameter and serve only imports;
   tests prove it. `docs/wasm-backend.md`: the lists of capabilities; the
   module interface stays version 3. Tools: none. Tests: corpus programs (an
   entry point and a test that take `Authority`, `share`, a logical
   permission, `confine Authority`), rejected forms, `tests/run_cli` (no
   option needed, built module), `tests/formatter_cli`. Size: 300 to 500
   lines of compiler, 250 of tests. Risk: medium: the test syntax reaches the
   parser, the formatter and every tool that reads a test's header, and
   `share` is the first prelude operation the module implements itself.
   `compiler/` gains: logical permissions without data, such as one that
   lets the build lift `BONE-RUN-003` for the embedded compiler.
3. **Data on capabilities** (4), `with` on a capability (3.3) and `Self` as a
   value (question 8). Built on 2026-12-23, with the text and every
   recommendation of [internal-authority-spec-3-5.md](internal-authority-spec-3-5.md)
   (sections 2 and 4: no new code; a parameter named like a field or the
   source is `BONE-RESOLVE-003`), the host unchanged; `compiler/` uses it
   after a seed update. `with` waits for this stage: before it a capability
   has no data field to name. Specification: `@capabilities`,
   `@record-update`, `@value-semantics`, `@mutation`, `@wasm` (the capability
   object), the grammar, the codes (`BONE-TYPE-011`, `-025`, `-042`,
   `BONE-PARSE-019`, a new `BONE-RESOLVE-016`). Code: `syntax.bone`,
   `parse_declarations.bone`, `resolver.bone`, `resolve_bodies.bone`,
   `typecheck.bone`, `type_calls.bone`, `type_expressions.bone`,
   `ownership.bone` (a field read copies; `with` does not move its left
   side), `type_authority.bone`, `lower.bone`, `lower_body.bone`, `ir.bone`,
   `wasm_emit_data.bone`, `wasm_emit_values.bone`, `wasm_emit_record.bone`,
   `format.bone`, `contract_view.bone`; `docs/wasm-backend.md`. Host: none;
   host capabilities have no fields. Tests: example (a) as a corpus program,
   each rejected form, `tests/contracts_cli`. Size: 1,200 to 2,000 lines.
   Risk: high: the representation of every capability value changes.
   `compiler/` gains: capabilities narrowed by data: a probe module's
   limits (`probes::LimitedModule`). The loader's reads are limited to
   package directories with the host's `subdirectory` instead (2026-12-25;
   section 12 of
   [internal-authority-spec-4-6-7.md](internal-authority-spec-4-6-7.md)).
4. **Narrowing in the tools** (5): `bone diff`'s `authority: narrowing
   guarantees less`, `bone contracts --stats`'s `narrowing states nothing`.
   Built on 2026-12-25, with the text and every recommendation of section 4
   of [internal-authority-spec-4-6-7.md](internal-authority-spec-4-6-7.md):
   a narrowing gives out the type it derives from, any other function that
   gives out a capability mints it, and both are reported; a lost or
   reworded `requires` counts. Code: `narrowing.bone` (the classification,
   by resolved declarations, carried in the boundary facts of
   `type_boundaries.bone`), `contract_vacuity.bone`, `contract_view.bone`,
   `contract_diff.bone`; `compiler/probes.bone` states the `ensures` of
   `LimitedModule.narrow` and `limited`, and `trials` and `probe_inputs`
   take a `probes::ProbeRunner` that only runs probes and tests.
   Tests: `tests/diff_cli`, `tests/contracts_cli`. Size: about 300 lines.
   Risk: low. `compiler/` gains: a weakened narrowing in its own code shows
   in review.
5. **Row parameter carrying capability effects** (7). Built on 2026-12-23,
   with the text and every recommendation of section 8 of
   [internal-authority-spec-3-5.md](internal-authority-spec-3-5.md).
   Specification: `@rows`, `@callbacks`, `@value-semantics`, `@lambdas`,
   `@prelude`, `@not-part`, the guarantees, the codes (`BONE-EFFECT-007`,
   `-008`). Code: `type_effects.bone` (`call_row` infers `E` in the caller's
   terms; `BONE-EFFECT-007` for effects on a callback's own parameters;
   `-008` for `inout`), `ownership.bone` (a bound operation given for a
   `borrow` parameter borrows its capability), `type_rules.bone` (a bound
   operation infers type arguments as a function does), `lower.bone`;
   `prelude/prelude.bone` (`map`, `filter`, `fold` and `sort_by` take their
   callbacks `borrow`). Back end, recursion, host: none. Tests: corpus
   programs passing host and Bone operations as callbacks, in both hosts,
   and the rejected forms. `compiler/` gains: helpers that take an output
   operation as a callback, after a seed update.
6. **Lambdas capturing capabilities** (7). Built on 2026-12-25, with the
   text and every recommendation of sections 5 and 7 of
   [internal-authority-spec-4-6-7.md](internal-authority-spec-4-6-7.md);
   `compiler/` uses it after a seed update. Specification: `@value-semantics`
   (calls borrow, question 10), `@lambdas`, `@callbacks`, `@wrappers`,
   `@mutation`, `@capabilities` (the source as `Self`), `@recursion`,
   `@boundaries`, `@not-part`, the codes. Code: `type_expressions.bone`
   (capture, a lambda's sources), `type_authority.bone` (what carries
   authority, returned function values), `type_rules.bone` and
   `typecheck.bone` (a result type's row, `-010`), `type_effects.bone`
   (`-007` by kind, a lambda's effects in its creator's terms),
   `ownership.bone`, `resolve_bodies.bone`, `parse_declarations.bone`,
   `recursion.bone`. Back end and host: none; a lambda's environment already
   counted what it holds, capability objects included. Tests: corpus
   programs in both hosts, the rejected forms, a memory test. `compiler/`
   gains nothing it needs (section 12 of that document).
7. **`bone contracts --authority`** and the guarantees (8, 9), with `bone
   diff`'s new-minting-function facet. Built on 2026-12-25, with the text and
   every recommendation of sections 8 and 10 of
   [internal-authority-spec-4-6-7.md](internal-authority-spec-4-6-7.md):
   every capability declared or held, the prelude's included; modules with
   counts; names as arguments; a changed `authority` clause as its own
   facet; new mintings and narrowings and those no longer so. Specification:
   `@bone-contracts` (`@contracts-authority`), `@bone-diff`, the summary, the
   guarantees, the status table. Code: a new `authority_view.bone`, from
   what `type_boundaries.bone` collects (the boundary check now hands its
   bounds and holds on, so they are found once), `contract_view.bone`,
   `contract_diff.bone`, `merge.bone`, the host's command line. Tests:
   `tests/contracts_cli`, `tests/diff_cli`, `tests/patch_cli`,
   `tests/merge_cli`. `compiler/` gains: "who can write files" answered for
   the compiler by one command, `bone contracts --authority compiler
   Directory`.

## 11. Questions decided on 2026-12-19

The owner accepted every recommendation below on 2026-12-19, and with them
the breaking change of question 5: programs that build a wrapper outside its
declaring module, such as the specification's `restrict` example, move that
construction into a function of the declaring module.

1. **Per-place allow-list** (`module ui.* holds only Console`) besides
   `confine` and `deny`? *Recommend* not yet; add it if manifests want it.
2. **Does a boundary on an interface cover its implementations?** *Recommend*
   no: each type on its own, plus the conversion rule (6.3). Keeps the check
   local; a sandboxed implementation stays usable.
3. **Declaring module implicitly allowed?** *Recommend* yes; it alone can build
   the capability, so a line would only add noise.
4. **Do a dependency's lines govern its users?** *Recommend* no for now; a
   library already guards construction (3.2).
5. **Minting rule for every capability, or only those with a source or
   fields?** *Recommend* every one: one rule; a fake comes from a function of
   its module.
6. **Supplying `Authority`:** whenever the entry asks, or only with a flag?
   *Recommend* whenever asked: it grants no host operation.
7. **Tests and `Authority`:** none, or a test parameter
   `test "…" (root: capability Authority) { … }` that `bone test` supplies?
   *Recommend* the parameter; otherwise logical capabilities are untestable.
8. **Naming the receiver:** bare field names and `Self` as a value, or an
   explicit `self` (decision C's wording)? *Recommend* bare names and `Self`,
   as operations already name their source and `derives_from Self`.
9. **Fields on interfaces?** *Recommend* no; an operation can return the value.
10. **Calling a capturing lambda:** borrows it, or moves it (as calling a bound
    operation held in a field moves the local today)? *Recommend* borrow, for
    bound operations too, so a callback can be called twice.
11. **Capturing lambdas in fields?** *Recommend* not in this version.
12. **`bone merge` with a boundary change on one side:** conflict, or report and
    keep ours? *Recommend* conflict; silently dropping theirs' narrowing widens
    authority.
13. **Diagnostic area:** a new `BONE-BOUNDARY`, or extend `BONE-AUTHORITY`?
    *Recommend* `BONE-BOUNDARY` for manifest rules, `BONE-AUTHORITY` for
    derivation in source.
14. **Budgets across calls** (mutable capability fields)? *Recommend* none: a
    budget is shared state and belongs to a host capability.
