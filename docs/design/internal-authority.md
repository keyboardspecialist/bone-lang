# Design: internal authority

Status: draft, 2026-12-19. Builds on four decisions the owner took on
2026-12-19 (A to D below); everything else is an open question in section 11,
each with a recommendation. Boundaries (section 6) are built next; the rest
waits for the back end's bootstrap (ROADMAP, "After v0.1").

Today a capability says which *host* authority a function may use. This design
lets a program state its *own* authority the same way: capabilities it
declares, carrying data, narrowed as they are passed down, and confined to
declared parts of the source. The aim is the project's thesis: a reviewer
reads a signature and the manifest, not the bodies, to know who can refund,
approve or write files, and a change that spreads authority shows up in
`bone diff` as a contract delta.

## 1. Decisions taken (owner, 2026-12-19)

- **A. Origin.** A capability may be declared in any module. Every capability
  value derives, at run time, from authority the entry point received. A
  capability that narrows a host capability derives from it, as a wrapper does
  today. A purely logical permission derives from a new host capability, the
  root `Authority`, which only the entry point can receive. A module mints its
  own logical capabilities only while holding `Authority` or a capability
  derived from it, and only in the module that declares the capability.
- **B. Boundaries.** Which parts of the source may hold which capabilities is
  declared in `bone.package`, by module or directory. A source edit cannot
  widen them, the checker enforces them, and `bone diff` and `bone merge`
  report a change to them.
- **C. Narrowing** is an ordinary operation whose `ensures` states that the
  result is no stronger (`result.limit <= limit`). It is checked at run time
  like every contract, and `bone diff` reports such an `ensures` getting
  weaker.
- **D. Timing.** Boundaries are built now; the rest after the bootstrap.

## 2. Worked examples

The four examples share one package, `shop`, whose entry module is `app`.

**(a) Refunds per account, with a limit.** The embedding host supplies a
`Payments` interface, declared in the package's module `payments`. `billing.refunds` declares `Refunds`,
a wrapper of `Payments` that carries data:

```bone
module billing.refunds

use payments.Payments

/// Authority to refund through the payment service.
public capability Refunds from payments: capability Payments {
    /// The one account refunds may go to, or none for any account.
    account: Option<Text>,
    /// The most one refund may return, in cents.
    limit: Int64,

    function refund(to: Text, cents: Int64) -> ()
    effects { payments.refund<Self> }
    requires { cents > 0 && cents <= limit && allows(account, to) }
    {
        payments.refund(to, cents)
    }

    /// The same authority, for one account and at most at_most cents.
    function narrow(to: Text, at_most: Int64) -> capability Refunds
    authority { result derives_from Self }
    effects { pure }
    requires { allows(account, to) }
    ensures { result.account == Option.some(to) && result.limit <= limit }
    {
        return Self with { account = Option.some(to), limit = min(at_most, limit) }
    }
}

public function allows(account: Option<Text>, to: Text) -> Bool effects { pure } {
    return match account {
        none => true
        some(only) => only == to
    }
}

/// Refund authority for any account, up to limit cents per refund.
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

**(b) A logger confined to one module.** Today's language plus a boundary:

```bone
module app.logging

/// Writes audit lines to standard error.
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

Only `billing.audit` (and the entry module, which builds the logger) may have
an `AuditLog` in a parameter, local, field or result; a function in
`billing.refunds` that takes one is `BONE-BOUNDARY-001`.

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
neither. The handler's signature shows which directory capability it has;
`app` shows which directory it is.

**(d) A logical permission minted from `Authority`.**

```bone
module billing.approval

/// Permission to approve invoices up to limit cents. No host operation.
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

/// Only a holder of ApproveInvoices can call this; it performs no effect.
/// (Contract view; the body is omitted.)
public function approve(permission: borrow capability ApproveInvoices, invoice: Invoice) -> Invoice
effects { pure }
requires { invoice.cents <= permission.limit }
ensures { result.approved_by == Option.some(permission.approver) }
```

```text
confine Authority to app, app.wiring
confine billing.approval::ApproveInvoices to app.wiring, billing.invoices
```

`app` takes `root: capability Authority` from the host and passes it, borrowed,
to `app.wiring`, which appoints approvers.

## 3. Program-defined capabilities

**3.1 Declaring.** Unchanged syntax: `capability C { … }`, with `: I` for an
interface and `from s: capability S` for a source. A capability with a source
or with fields (section 4) is not an interface, even with no operations, so
`ApproveInvoices` above is a wrapper of `Authority` with no operations.

**3.2 Minting.** A capability literal `C { … }` is allowed only in the module
that declares `C` (`BONE-AUTHORITY-002`). Other modules get one from a function
of that module, whose `authority` clause shows what it derives from. With a
source, the literal takes the source by value, as a wrapper's does now; without
one the capability holds no authority (`FixedClock {}`), as now. So "minting
a logical capability while holding `Authority`" is just building a wrapper
whose source is an `Authority`, or a capability derived from one.

**3.3 Copying in the declaring module.** `x with { f = e, … }` on a capability
builds a new value of the same type with the same source and the named fields
changed. It is allowed only in the declaring module, may name only data fields
(never the source), and `x` may be borrowed: the result derives from `x`. This
is how Bone code does what the host's `subdirectory` does, deriving a second
value while keeping the first; outside the declaring module a capability can
be neither built nor copied. (`BONE-TYPE-011` today forbids `with` on a value
holding a capability; this lifts it for exactly this case.)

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

**3.5 `authority { result derives_from p }`** is unchanged in form and now also
covers: a literal with source `s` derives from `s`; `x with { … }` derives
from `x`; `share()` derives from its receiver; a field read is data and
derives from nothing. The checker already tracks origins
(`compiler/type_authority.bone`); it gains these three cases.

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
- **`bone contracts`** shows the declaration in full: source, fields with
  their documentation, operations with contracts. Fields are the capability's
  data contract.

## 5. Narrowing

A *narrowing* is a function or operation with `authority { result derives_from
p }` whose result has the type of `p`, or a wrapper of it. Its `ensures` states
how the result relates to `p`: fields no larger (`result.limit <= limit`),
equal where they must not change (`result.account == account`), or a stated
subset (`allows(account, to)`). Nothing else is special:

- It is checked on every call, at run time, as every `ensures` is; a narrowing
  that widens stops the program with `BONE-RUNTIME-ENSURE-VIOLATION`.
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

C unit and CLI tests (`tests/packages`, `tests/diff_cli`, `tests/merge_cli`),
each case also run through the Bone front end (`tests/compiler_front_end.py`):

1. Parsing: valid lines; each malformed form; a directory with `..`.
2. `003` for each kind of bad name; `004` for a module and a directory.
3. `001` for a by-value, `borrow` and `inout` parameter; a result; a `let`
   from a call with no capability parameter; `f(g())`; a field read; a record
   and a tuple holding the capability; a bound operation taken as a value; a
   test; a lambda's body.
4. An entry point in a module the boundary leaves out.
5. Wrappers: holding the wrapper outside the source's places is fine; a
   wrapper declared outside them is `001` at its `from` clause.
6. Interfaces: `002` for a confined capability passed as a looser interface;
   none when the interface is confined as tightly.
7. Declaring module allowed implicitly; `005`.
8. `confine` union over two lines; `deny` over `confine`; `.*` against a
   module and its children; a module split across two directories.
9. Dependencies: the root confines `Console`, a transitive dependency holding
   it fails at the dependency's file; a dependency's line does not bind the
   root.
10. `bone diff`: widened, narrowed, reordered (nothing), `holds added`, a
    moved declaration. `bone merge`: theirs-only boundary change; a
    violation as a semantic conflict. `bone patch` rejected. `bone contracts`
    header. JSON locations in `bone.package`.
11. A corpus program with boundaries (`tests/programs/`) runs identically in
    both back ends: boundaries change no behavior.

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

- **`bone contracts`** shows fields (section 4) and boundaries (6.5).
  `--authority` prints, per capability: where it is declared, its source,
  the functions that mint or narrow it with their `ensures`, the places the
  manifest allows and the modules that hold it. This is the answer to "who
  can reach refunds", read without bodies.
- **`bone diff`** reports: capability parameters added or removed (existing
  `authority added:`), `holds added:` and `holds removed:`, a holding
  declaration that moved module, a boundary widened or narrowed, a narrowing
  whose `ensures` got weaker, and a new minting function (an `authority`
  clause on a new declaration). All feed the summary's `authority:` line.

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

Each stage: specification text approved by the owner, then built in both
front ends (C and `compiler/`) and both back ends, with corpus programs.

1. **Boundaries (now).** Section 6: manifest syntax in both loaders, the
   holding check after type checking in both front ends, `bone contracts`,
   `bone diff`, `bone merge`, the tests of 6.6. No back-end work beyond a
   corpus program.
2. **Minting in the declaring module** (3.2) and `with` on capabilities
   (3.3). Removes construction elsewhere, which may break existing programs;
   the corpus says how much.
3. **`Authority`** (3.4): prelude, host supply in the interpreter, Wasm and
   `host/bone.mjs`; `BONE-AUTHORITY-003`.
4. **Fields and narrowing** (4, 5): declaration syntax, representation in both
   back ends, `bone contracts` and the narrowing facet of `bone diff`.
5. **Row parameter with capability effects** (7).
6. **Lambdas capturing capabilities** (7), with the recursion and boundary
   rules.
7. **`bone contracts --authority`** and the rewritten guarantees (8, 9).

## 11. Open questions

1. **A per-place allow-list?** Options: only `confine` and `deny`; also
   `module ui.* holds only Console`. *Recommend* the two forms now; add the
   third if real manifests want "this directory holds nothing else".
2. **Does a boundary on an interface cover its implementations?** Options:
   yes (any `Files` implementation is denied where `Files` is); no, each type
   on its own, with the conversion rule of 6.3. *Recommend* no: it keeps the
   check local, and a sandboxed implementation stays useful.
3. **Is the declaring module implicitly allowed?** *Recommend* yes, since it
   alone can build the capability; the alternative only adds lines.
4. **Do a dependency's lines govern its users?** Options: no (6.2); yes,
   letting a library confine its own capabilities in programs that use it.
   *Recommend* no for now; a library guards construction already (3.2).
5. **Minting rule for every capability?** Options: every program capability,
   including source-less fakes; only those with a source or fields.
   *Recommend* every one: one rule, and a fake is built by a function of its
   module.
6. **How the host supplies `Authority`.** Options: whenever the entry point
   asks; only with a flag (`--authority`). *Recommend* whenever asked: it grants
   no host operation, and the entry point is trusted by definition.
7. **Tests and `Authority`.** Options: tests get none, so logical capabilities
   are tested only through the entry point; a test may declare one parameter
   `test "…" (root: capability Authority) { … }`, which `bone test` supplies.
   *Recommend* the parameter.
8. **Naming the receiver.** Options: fields by bare name and `Self` as the
   value (`Self with { … }`, matching `derives_from Self`); an explicit
   `self` as in decision C's wording. *Recommend* bare names and `Self`, as
   operations already name their source.
9. **Fields on interfaces?** *Recommend* no: an interface states behavior, and
   an operation can return the value.
10. **Calling a capturing lambda.** Options: a call borrows it; a call moves it
    (as calling a bound operation held in a field moves the local today).
    *Recommend* borrow, and the same for bound operations, so a callback can
    be called twice.
11. **Capturing lambdas in fields.** *Recommend* not in this version: only
    locals, parameters and results with an `authority` clause.
12. **`bone merge` and a boundary change on one side.** Options: conflict;
    report and keep ours. *Recommend* conflict: dropping theirs' narrowing
    silently would widen authority.
13. **Diagnostic area.** Options: a new `BONE-BOUNDARY`; extend
    `BONE-AUTHORITY`. *Recommend* `BONE-BOUNDARY` for manifest rules and
    `BONE-AUTHORITY` for derivation in source (002, 003 above).
14. **Budgets across calls.** Options: none in the language; `inout`
    capabilities with mutable fields. *Recommend* none: a budget is shared
    state, which belongs to a host capability.
