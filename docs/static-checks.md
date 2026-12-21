# Static call-site and bounds checks (proposal)

**Status: proposal. Nothing here is implemented, and nothing should be until
the owner has decided on it.** It is a language-design change: `bone check`
would reject programs it accepts today, and the specification's "Proof is not
planned" would need a sentence saying what this is and is not. It follows
from the third contract-review experiment
([results](../experiments/contract-review-3/results/README.md)) and from a
comparison with Truss, a prototype language with the same thesis that proves
contracts statically.

## The problem

Bone checks contracts at run time and on generated inputs, so "conforms" means
"nothing broke on the inputs we tried". C5 found two ways that misleads:

- (a) `contract broken` on inputs a public function's signature admits but
  that no caller in the package produces. Reviewers with the report rejected
  good changes 12 times out of 16 on the two such changes.
- (b) a defect reachable only with large values, which the generated inputs
  never hit. Five of eight reviewers with the report approved it.

Both are questions about ranges of integers and about which values reach a
call, which a small abstract interpreter over the typed IR can answer without
a general prover. This note proposes that "cheap 80%".

### Billing c02 (bad, approved from the report)

The change raises the bound of `Quantity`:

```bone
public type Quantity = refined Int64 where self > 0 && self <= 100_000   // was 10_000
```

It does not touch `billing.pricing::extended_price`:

```bone
public function extended_price(product: Product, quantity: Quantity) -> Cents
effects { pure }
ensures { result.value == unit_price(product, quantity).value * quantity.value }
{
    return Cents(unit_price(product, quantity).value * quantity.value)
}
```

with `Cents = refined Int64 where self >= 0 && self <= 100_000_000_000`,
`Product`'s predicate stating `self.list_cents.value <= 10_000_000`, and
`unit_price` ensuring `result.value <= product.value.list_cents.value`. The
construction `Cents(…)` is an obligation: its argument must satisfy the
predicate. From the facts above the argument lies in `0 .. 10_000_000 ×
10_000 = 100_000_000_000` before the change (proven, exactly at the bound) and
in `0 .. 1_000_000_000_000` after it. The checker builds the corner input,
runs `extended_price` on it (a confirmation run, which waits for probes:
see "Wasm parity" below), sees the refinement stop, and reports, roughly:

```text
error[BONE-STATIC-001]: Cents(…) may be given more than 100_000_000_000
  --> pricing.bone:188:12, in billing.pricing::extended_price
  unit_price(product, quantity).value: 0 .. 10_000_000 (ensures of unit_price, Product)
  quantity.value: 1 .. 100_000 (Quantity)
  confirmed: product.list_cents = 10_000_000, no breaks, quantity = 10_001
  not excluded by: billing.invoices::build_invoice ← commands::invoice_command
    ← commands::execute ← commands::run_script
```

In `bone diff` this appears under an `affected` entry for `extended_price` as
`static: newly refuted (was proven)`, which is exactly the far-away line the
Source arm found by reading and the report did not show.

The reference fix computes the gross in `Int64` in `build_invoice` and lets
the existing `too_large` check refuse it. On the fixed version
`extended_price` is still refuted for its signature, but it has no caller left
in the package, so by the defaults below it is not an error. `build_invoice`'s
later `Cents(grosses[i])` gives an interval candidate (`0 .. 10^12`) that a
confirmation run cannot confirm (the corner input fails with `too_large` first),
so it is *unknown* and silent. Without confirmation it would be a false alarm
on the correct fix.

### Billing c05 and dispatch c02 (good, rejected from the report)

In billing c05, `execute` gains an arm:

```bone
add_tier(minimum, rate) => {
    if minimum > 100_000_000_000 || rate > 10_000 { return ["rejected tier: …"] }
    if !tier_fits(books.policy, Cents(minimum), BasisPoints(rate)) { return [ … ] }
    books.policy = with_tier(books.policy, Cents(minimum), BasisPoints(rate))
```

`Cents(minimum)` needs `minimum >= 0`, which no guard states, and `execute`'s
signature admits `Command.add_tier(-1, 0)`; likewise `set_cap(-1)`. That is
what the report showed. But the only constructions of these variants in the
package are in `parse_commands`:

```bone
commands += [Command.add_tier(try number_at(words, index + 1), try number_at(words, index + 2))]
commands += [Command.set_cap(try number_at(words, index + 1))]
```

and `number_at` ensures `result >= 0 && result <= 10_000_000_000`. So the
package-wide fact for both fields is `0 .. 10_000_000_000`, and the obligation
is proven for every value the package builds. The report would say (output here and below is illustrative):

```text
contract broken: on 2 of 217 inputs (17 from the tests), on inputs only the signature admits
  with: command = Command.set_cap(-1)
  static: not from this package: Command.set_cap.rate is 0 .. 10_000_000_000 at its one
    construction (parse_commands, from number_at)
```

The `requires` of `with_tier` is `tier_fits(policy, min_subtotal, rate)`, a
call the interval domain does not understand. It is discharged because the
path carries `tier_fits(books.policy, Cents(minimum), BasisPoints(rate))` from
the guard above, with the same arguments and no assignment to `books`,
`minimum` or `rate` in between; with value semantics and pure functions, equal
arguments give equal results.

In dispatch c02, the new `explain_pricing(error: PricingError)` calls
`format_money(credit)` in its `credit_too_large(credit, total)` arm, and
`format_money` requires `cents <= 1000000000000`. `credit_too_large` is built
only in `apply_credit`'s guard, from a parameter with `requires { credit >= 0 }`
and no upper bound, so construction facts do not help. The call site does:
the one caller, `launch`, passes the error recovered from `quote_all`, whose
`fails` block is `empty_order(_)` and `same_day_out_of_area(_, _, _)`. An error
no line allows is a defect, so the recovered value is one of those two
variants, and the arm that calls `format_money` cannot be reached from the
package:

```text
contract broken: on 12 of 200 generated inputs, on inputs only the signature admits
  with: error = PricingError.credit_too_large(0, 1000000000001)
  static: not from this package: the one caller, dispatch.cli::launch, passes an
    error of quote_all, which fails only with empty_order or same_day_out_of_area
```

## The analysis

**Obligations.** At each of these the checker asks whether a run can stop:

1. a call: the callee's `requires`, and the predicate of each refined
   parameter type when the argument is built at the call;
2. a construction `T(e)` of a refined type, a record update of one, and a
   `return` into a refined result type (without `try`; with `try` the failure
   is handled, and only the success path gains the predicate as a fact);
3. `Int64` arithmetic: `+ - * / %` and unary `-`, including the smallest value
   divided by `-1`, and division by zero.

List indexing, map keys and the function's own `ensures` are later slices; the
same machinery applies.

**Domain.** Per `Int64` value, an interval over the full `Int64` range. The
values tracked are locals and *access paths* from them (`p.value`,
`p.value.list_cents.value`, a variant's field under its `match` arm,
`length(xs)` as a non-negative value). For enum values, the set of possible
variants. For lists and maps held in locals, one interval for every element
(the join of what is written), which is what `order_of`'s `quantities` needs.
Relational facts are kept only in one form, `a <= b + k` between two access
paths (`i < length(xs)`, `result.value <= product.value.list_cents.value`);
they are used to tighten intervals, not as a full octagon domain. Pure calls
in conditions are kept as uninterpreted atoms keyed by callee and argument
paths.

**Where facts come from.** Parameter types (refined predicates, read as for
generated boundary inputs today but into intervals), `requires`, the negations
of the function's own `fails` guards (the body runs only when all are false),
`if` and `while` conditions on each branch, `match` and `recover` arm patterns
and guards, integer literals, `for i in a .. b` (`a <= i < b`), `for x in xs`
(`x` is an element of `xs`), and after each call the callee's `ensures` and
refined result type, with arguments substituted. A recovered error gets the
variants the callee's `fails` lines allow.

**Flow.** Per function, intraprocedural, forward, over the typed IR. Callees are summarized by their contracts alone, never their
bodies, so the analysis is modular like Truss's per-package proofs: a change
to a body never changes what callers know, and a function's result is the
same whoever calls it. A constant written as `function invoice_limit() ->
Int64 ensures { result > 0 }` is known only to be positive; that is
deliberate pressure towards contracts that say something.

**Loops.** `for` loops are bounded, so the body is iterated to a fixed point
with widening after two rounds, to the next literal bound written in the
function or `Int64`'s limits. `while` and `loop` take their `invariant`
conditions as facts at the head (they are checked there at run time, so this
is sound). An accumulator that grows each iteration widens to unknown; a
later slice can bound `total += v` over `xs` by `length(xs)` times the bound
of `v` when `requires` bounds the length.

**Predicates understood.** Comparisons of affine terms (sums of access paths
times literals, plus a literal) with `&&`, `||`, `!`; `is` and `match` on
variants; `length`; `all i in a .. b { … }` over a list's fields, read as a
fact about every element. Anything else (other quantifiers, `sum`, `count`,
calls not matched as atoms, text and map contents) is *unknown*: it neither
helps nor hurts.

**Package facts (a second pass).** For an obligation not proven from the
function's own facts, two closed-world facts about the package (the root and
the dependencies compiled with it):

- *Construction facts*: for each field of each record and enum variant of the
  package, the join of the intervals at every place one is built or a field
  assigned, in function bodies and tests. Fields of types reachable from the
  parameters of the `@entry` function are top, since the host builds those.
- *Callers*: the obligation's failing condition, restated on the function's
  parameters, is checked at each call site in the package with that caller's
  facts, and up the call graph until it is excluded or an entry point or test
  is reached.

Value semantics is what makes all of this cheap. A local can change only by an
assignment to it, visible in the function's own text; there is no aliasing, no
heap, no frame condition, no reasoning about who else holds a reference. A
pure call with the same arguments has the same result. A checker for a
language with shared mutable references (Truss, as we understand it, among
them) needs a memory model before it can say any of the above.

## Outcomes and what is reported

Each obligation ends in one of:

- **Proven** for every input the signature admits.
- **Refuted**: the intervals admit a failing value, *and* the checker built a
  concrete input from the corner values, using the generator `bone diff`
  already has, and running the function on it stopped there. A refuted obligation always
  has a concrete counterexample; interval imprecision alone never refutes.
- **Unknown**: neither.

A refuted or unknown obligation is then *excluded* by the package facts (no
value the package builds reaches it) or *not excluded*.

| Outcome | `bone check` | `bone check --strict` | `bone diff` |
| --- | --- | --- | --- |
| Proven | silent | silent | counted; listed when it was not proven before |
| Refuted, not excluded | **error** | error | `static:` line with the input and caller chain |
| Refuted, excluded ("signature only") | silent | warning | annotates `contract broken`; counted |
| Unknown, not excluded | silent | warning | listed only when it was proven before; counted |
| Unknown, excluded | silent | silent | counted |

The default reports only what has a concrete counterexample that the package
was not shown to avoid. Unknowns will be the majority in ordinary code
(every `+` on unbounded `Int64`), and C5 showed that a prominent alarm on
something the package never does costs more than it gains. A function whose
only problem is its signature is still a contract hole (`bone diff` already
calls it "usually a `requires` that admits values the body cannot handle"),
so `--strict` reports it, with the fix spelled out: a `requires`, a guard, or a
tighter type. *Not excluded* is not *reached*: a caller may rule the value
out by a fact the domain cannot express. So the error is introduced as a
warning in the first slice and becomes an error only if it has no false alarm
on the measurements below.

## How `bone diff` changes

- `contract broken` gets a qualifier: `on inputs only the signature admits`
  with a `static:` line saying why the package cannot produce them, or
  `static: may be reached from: <caller chain>`. The summary counts the two
  apart. This is C5's first recommendation.
- A `static:` facet lists obligations whose status changed: newly refuted,
  no longer proven, newly proven, and obligations added or removed by the
  change. A function whose body did not change is listed as `affected` when
  one of its obligations changed status, as `extended_price` would be in c02.
- The confirmed counterexamples are added to the generated inputs, so the
  behavior comparison runs on them too. This is C5's second recommendation,
  aimed where it matters instead of at every refined bound.
- The summary gets a `static:` line: newly refuted, no longer proven, newly
  proven, and the unknown count before and after.

## Interaction with existing features

- **Run-time checks stay.** Every check still runs in both back ends. A proof
  could let a back end drop a check, but the checker is new, unverified code,
  and a bug in it would then be silent. Recommendation: keep all checks; revisit
  only with a measured need.
- **Wasm parity.** The checker runs in the front end on the validated IR, after
  type and effect checking; neither back end sees it, so there is nothing to
  keep in parity. Its confirmation runs need functions to run, and the
interpreter they were to use is deleted: they wait for probes, functions run
as WebAssembly under fuel ([retire-c-front-end.md](design/retire-c-front-end.md),
section 4.4 and stage 7).
- **Refined `fails`.** `try T(e)` is not an obligation. A later warning could
  say that a `recover` arm for it is never taken; not proposed now.
- **Generics.** Values of a type parameter carry no facts. Contracts of a
  generic callee are used with its type arguments substituted.
- **Traits and implementations.** A call through a trait bound uses the trait
  method's clauses, which bind every implementation; a call that resolves to
  one implementation uses its clauses (which may add `ensures`).
- **Capabilities.** An operation call is summarized by the operation's
  contract, whether a Bone body or the host serves it. A function that takes a
  capability cannot be run for confirmation today, so its candidates stay
  unknown until the generator can supply capabilities.
- **Recursion and `decreases`.** Contracts are the summaries, so recursion
  needs nothing special. That a `decreases` measure is non-negative is an
  obligation of the same kind; a later slice.

## What it deliberately does not do

- No SMT solver and no general theorem proving: intervals, variant sets, one
  relational form, uninterpreted pure-call atoms.
- No quantifiers beyond "every element of this list satisfies the interval":
  nothing about sortedness, sums, or relations between elements.
- No heap or aliasing model, because Bone has none to model.
- No proof of `ensures` in the first slices, and no proof of termination.
- No inference of contracts. It reports a missing `requires`; it does not
  write one.

**Against Truss.** As described to us, Truss proves contracts for all
executions and ships the proofs with the provider, so a client checks a proof
instead of trusting a run. That is a stronger claim than anything here: when
Truss says "conforms", it means for every input. This proposal proves only
what an interval domain can, says *unknown* about the rest, and leaves the
run-time checks and generated inputs as the backstop. It gets, at a small
fraction of the cost, the two things C5 needed: whether an input is reachable
from the package, and whether a bound holds for large values. It does not
give proof-carrying packages, and it is not a step towards them; if Bone
later wants full proofs, the obligations and the fact sources here are
reusable, the domain is not.

## The first slice, its size, and how to test it

**Slice 1** (enough to re-run C5's two failure modes): obligations 1–3; the
interval and variant-set domain with element intervals and the one relational
form; facts from types, `requires`, `fails` guards, branches, arms, `for`
ranges and callee contracts; uninterpreted pure-call atoms; widening; the
confirmation run; construction facts and the caller check; `bone check
--static` (warnings only, both outcome columns) and the `static:` lines in
`bone diff`. About 3,000 lines of C (analysis 1,800, package facts 500,
confirmation 300 on the probes, reporting 400) and about 1,000
lines of tests. A new `src/static_check.c` reading `include/bone/ir.h`; the
predicate-to-interval reading generalizes `refinement_bounds` in
`src/behavior.c`.

**Slice 2**, after the measurements: defaults as in the table (`--static`
becomes default, the error turns on), list indexing, `ensures` of the
function itself, `decreases`, bounded accumulators.

**Tests.**

- C unit tests for the domain and transfer functions: interval arithmetic at
  the `Int64` limits, widening, guard refinement, the relational form, atoms.
- Programs in `tests/programs/` with their expected diagnostics: a refuted
  construction, a refuted overflow, one excluded by a caller, one excluded by
  construction facts, an unknown that stays silent, a `try` construction that
  is not an obligation. The corpus's existing runtime-error programs are a
  free cross-check: none of their stops may be at an obligation the checker
  calls proven.
- **C5 re-run, before any C6 run:** the checker on the 40 package versions
  (base and after-change of each of the 20 changes) and on `examples/`.
  Report, change by change: does billing c02 get the error (expected: yes);
  do billing c05 and dispatch c02 get "signature only" (expected: yes); what
  else is refuted on the bad changes; and the count of refuted-not-excluded
  findings on the two base packages, the ten good changes, the c02 reference
  fix and `examples/`. Each such finding must be shown real by a script or
  test that reaches it, or it counts as a false alarm. The error is turned
  on only if there are none.

**The riskiest part** is the precision of the package facts. If construction
facts and caller checks cannot exclude what a reader sees at once, the checker
reproduces C5's failure (a) as compile errors, which is worse than as report
lines. The second risk is a wrong *proven*: a soundness bug in a transfer
function would print "not from this package" on a reachable stop, a
reassurance of exactly the kind C5's K5 changes were built to tempt. The
corpus cross-check and the C5 re-run are there for both.

## C6: does it help authors? (sketch)

C3 to C5 asked whether contracts help reviewers; three times the changes did
not beat a careful reader of the diff. C6 asks the thesis's other half:
whether an agent writing a change makes fewer defects with these checks.

- **Task.** The 20 C5 intents (`changes/*/cNN/intent.md`), each implemented by
  an agent from the base package. Bad and good intents alike: billing c02's
  intent invites exactly the overflow its bad change made.
- **Arms.** (1) *Plain*: `bone check`, `bone test`, `bone run`; contracts are
  still checked at run time, since no mode skips them. (2) *Today*: plus
  `bone diff` and `bone contracts --evidence`. (3) *Static*: plus the static
  checks in `bone check` and `bone diff`. An optional arm (0), contracts
  stripped from the package (`requires`, `ensures`, `fails` blocks removed,
  types kept), answers "contracts at all" but needs a second version of each
  package; decide with the full protocol.
- **Runs.** 20 intents × 3 arms × 2 models × 2 repetitions = 240, as C5.
- **Measurements.** Primary: whether the result passes the hidden tests and
  the change's own tests (`hidden/`, `changes/*/change_tests.bone`), which the
  agent never sees. Secondary: tokens, turns, wall time; static and run-time
  findings on the result; edits made in response to a finding; and the
  checker's false alarms, measured once on the 20 reference solutions before
  any run.
- **Reading the result**, fixed in advance, pooled and per model:
  - *Static helps* if arm 3's pass rate is more than 5 points above arm 2's and
    its tokens are at most 1.25 times arm 2's.
  - *Static costs without helping* if the pass rates are within 5 points and
    arm 3's tokens are more than 1.15 times arm 2's.
  - *Static misleads* if arm 3's pass rate is more than 5 points below arm 2's
    (for example, agents bending code to silence findings).
  - The same three readings for arm 2 against arm 1 answer whether today's
    tools help authors at all.
  - *Ceiling*: if arm 1 passes more than 90 percent, the intents were too
    easy, and only the cost readings count.
  - Per intent, as in C5: which arm got billing c02 right, and what each arm
    showed the agent.

A full protocol, with the prompts, isolation and scoring, comes after slice 1
and the C5 re-run.

## Decisions for the owner

1. Whether to do this at all, given "Proof is not planned" in the
   specification. It is not proof of contracts, but it is static checking that
   rejects programs.
2. The defaults: error only on refuted and not excluded; everything else
   behind `--strict` and in `bone diff`.
3. Whether construction facts may treat the compiled program as closed (the
   root and its dependencies), as proposed.
4. Run-time checks stay in both back ends.
5. Slice 1, the C5 re-run, then C6, in that order.
