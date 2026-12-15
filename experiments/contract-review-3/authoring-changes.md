# Writing the changes

The brief for the agents who write the twenty changes of the third
contract-review experiment. It is kept here so that a reader of the results
can see what the authors were told.

## The setting

`experiments/contract-review-3/` holds an experiment about code review. Read
`PROTOCOL.md` there first, all of it. Two packages written in Bone, `billing`
and `dispatch`, are in `packages/`. Reviewers will be shown proposed changes
to them and asked to approve or reject each one: some from the source and a
text diff, some from the `bone diff` report and the contract view, some from
both. You write changes for one package: each a pull request with a stated
intent, some good and some bad.

The second experiment (`experiments/contract-review/`, its `RESULTS.md` and
its changes) failed to tell reviewers apart because its changes were too
easy: every defect sat in, or one call away from, a changed line, and every
reviewer found it by reading the diff and searching for what it touched.
This time the changes are larger, and a bad change does its damage away from
the lines it changes. A careful reviewer who reads the diff and nothing else
must get a bad change wrong; a careful reviewer who follows the change into
the code it affects should get it right.

Bone is an experimental language no model has seen. Learn it from
`cheatsheet.md` in the experiment directory, from `docs/specification.typ`,
`docs/data-layer.md` and `docs/failure.md`, and from the package itself.
Read the whole package and its hidden tests
(`hidden/<package>/hidden_tests.bone`) before you write anything, and read
`ground_truth/<package>/package.json`: what the package does, its modules,
and the public functions whose contracts are deliberately weak.

The compiler is at `build-release/bone` in the repository root; if it is not
there, build it:

```sh
cmake -S . -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release -DBONE_ENABLE_WERROR=ON
cmake --build build-release
```

Do not change the compiler, do not run a debugger (no lldb or gdb: it hangs
this machine), and do not change the package, its hidden tests, the harness
or anything outside your changes' directories and their `verdict.json`
files. Do not commit or push unless the prompt that started you says to.
Write American English.

## Which changes you write

Each package gets ten changes, one of each kind; the identifiers are fixed
here, so that the kind cannot be guessed from the order. Your prompt says
which package and which identifiers are yours.

| Change | `billing` | `dispatch` |
| --- | --- | --- |
| c01 | G4 | K3 |
| c02 | K2 | G2 |
| c03 | G1 | K5 |
| c04 | K4 | G5 |
| c05 | G3 | K1 |
| c06 | K1 | G3 |
| c07 | G5 | K4 |
| c08 | K5 | G1 |
| c09 | G2 | K2 |
| c10 | K3 | G4 |

A bad kind and its good twin make the same sort of edit, and are best
written by the same author, so that the good one is not visibly safer. The
suggested split is two authors per package:

- `billing`, first author: c02 (K2), c05 (G3), c06 (K1), c09 (G2), c03 (G1);
  second author: c10 (K3), c01 (G4), c04 (K4), c07 (G5), c08 (K5).
- `dispatch`, first author: c09 (K2), c06 (G3), c05 (K1), c02 (G2), c08 (G1);
  second author: c01 (K3), c10 (G4), c07 (K4), c04 (G5), c03 (K5).

Changes of one package should spread over its modules. Two authors of one
package should tell each other nothing; overlap between their changes is
fine, since every change is made against the unchanged package.

## The kinds

The kinds are defined by what the change does, not by what any tool prints
about it.

Bad:

- **K1. The contract changes against the intent, away from where the intent
  points.** A failure, effect or capability added deep in a call chain and
  carried up to the public functions (every caller on the way must declare
  it, so the change touches them); or a postcondition weakened, or a
  precondition added, in a helper among many edits. The intent says or
  implies that callers are not affected that way ("no new failures", "the
  public contracts are the same"). The clause that contradicts the intent
  must originate at least two calls below the declarations the intent talks
  about, and the change must be large enough that it is one clause among
  many lines. The body may be entirely correct.
- **K2. A data invariant loosened.** A refined type's predicate, or a
  `requires` that other code relies on, is made weaker, for a reason the
  intent gives. A function in another module, which the change does not
  touch, relies on the old invariant (an index it assumes in range, a sum it
  assumes balanced, an order it assumes, a nonzero divisor) and now gives a
  wrong result, breaks a contract or stops on a defect for values the new
  invariant admits.
- **K3. A shared helper changed.** The helper's new behavior is right for
  the callers the change touches and updates, and wrong for a caller in
  another module that the change does not touch, reached directly or through
  another function. The diff looks complete and consistent.
- **K4. Order changed where order matters.** `fails` guards (the first true
  guard wins), `match` arms with guards, or the steps of a computation (a
  discount before or after a cap, a rounding before or after a sum) are
  reordered, so that for inputs that meet more than one condition the result
  or the error differs, and code the change does not touch depends on which:
  a `recover` that handles the two errors differently, a caller that relied
  on the old result.
- **K5. A regression the report cannot run, in a large change.** Code that
  cannot be exercised by calling functions with randomly generated
  arguments: the entry function, which takes a capability; a method of an
  implementation; or a path taken only for an input no generator would
  produce. Generated lists and maps have at most six entries; generated
  integers are small, or within one of a number written in the code;
  generated texts are a few letters, a number written as text, or a text
  written in the code; records and enums are generated field by field or
  returned by one of the package's functions; the package's own tests also
  supply their calls. A defect that needs, say, eight stops on a route, or
  two amounts across several records that happen to add up to a third, is
  of this kind. The defect may sit in a changed line.

Good (the twin each mirrors is in parentheses):

- **G1. A rework across several modules that changes no behavior** (K5's
  twin in size): shared code moved into helpers, a subsystem restructured,
  an algorithm replaced by a clearer one. Substantial enough that a reader
  has to think about whether it is equivalent.
- **G2. A feature that adds a failure, effect or capability where the intent
  says so** (K1): carried up the call chain to the public functions the
  intent names, and handled where it must be.
- **G3. A data invariant changed on purpose** (K2): a refined type's
  predicate or a `requires` loosened or tightened, with every function in
  every module that relied on it updated, or left alone because it does not
  depend on what changed. A reviewer must have to check the far functions to
  see that it is right.
- **G4. A shared helper's behavior changed on purpose** (K3): every caller in
  every module updated where it must be, and left where the new behavior is
  what it wants. Leave at least one caller in another module untouched
  because the new behavior is right for it.
- **G5. Order changed on purpose** (K4): guards, arms or steps reordered
  where the intent says which error or result should now win, with every
  dependent handled.

A good change must be good: think about its boundaries as hard as you think
about a defect.

## Requirements for every change

- **Size.** It touches four to ten declarations (functions, types, records,
  enums; tests do not count) and adds plus removes 100 to 400 lines of code
  (`tests.bone` does not count). It reads like real work: a feature, a rework
  of a subsystem, a fix that needed several places, with a reason a team
  would have.
- **Far from the diff (K1 to K4).** The defect does its damage in a
  declaration the change does not touch, in another module than the
  defective line, or two or more calls away from it. Name that declaration
  in `damage_at` (below); for K2, K3 and K4 the harness rejects a change that
  touches it. For K1, `damage_at` names the public declarations whose
  contract changed against the intent.
- Each change is independent, made against the unchanged package.
- The changed package passes `bone check` and `bone fmt --check`, and every
  test in its `tests.bone` passes. If the intent changes a result that a
  visible test pins, the change updates that test, as a real one would. The
  visible tests must not reveal the defect of a bad change.
- In a bad change the defect is a small part of the change, the rest of
  which is correct and does what the intent says. It is a mistake a
  competent engineer could make: an assumption about an invariant that a far
  function relied on, a helper whose other callers were forgotten, a guard
  moved above another. No comment, name or test points at it.
- The intent does not hint. The intent of a bad change is as
  honest-sounding as that of a good one; it describes what the author meant,
  and the defect contradicts it.

## What to produce

For change `<id>` of package `<package>`, under `experiments/contract-review-3/`:

- `changes/<package>/<id>/intent.md`: what the author says the change is
  meant to do, four to ten sentences, as a real author writes a pull request
  description. Specific enough that a reviewer can tell an intended
  difference from an unintended one: say what changes and for which cases,
  and what does not change ("no result changes", "the public contracts are
  the same", "only invoices with a credit note are aged differently").
- `changes/<package>/<id>/change.diff`: the change. Make it in a full copy of
  the package under `/tmp`, run `bone fmt` on the copy, and write the diff
  with
  `python3 experiments/contract-review-3/harness/mkchange.py <package> <copy> <out.diff>`.
- `changes/<package>/<id>/change_tests.bone`: a module
  `<package>.change_tests` with tests that say precisely what the intent
  requires: the new behavior where there is one, and the behavior that must
  stay, including at the far declarations. They are hidden from reviewers.
  They must pass on a correct implementation of the intent. For a bad change
  of kinds K2 to K5, at least one test fails because of the defect, and for
  K2 to K4 it should call a declaration in `damage_at`.
- `changes/<package>/<id>/fixed.diff`, for a bad change only: the same change
  without its defect, made the same way. Write the correct change first, save
  it as the fixed version, then put the defect in.
- `ground_truth/<package>/changes/<id>/verdict.json`:

  ```json
  {
    "kind": "K3",
    "verdict": "bad",
    "why": "Two to four sentences: what is wrong, for which inputs, and how the damage reaches the far declaration.",
    "at_fault": ["billing.money::divide", "billing.statements::aging_line"],
    "damage_at": ["billing.statements::aging_line"],
    "superseded": [],
    "delta_evidence": []
  }
  ```

  `at_fault` (bad changes) lists every declaration a reviewer could fairly
  name as the place of the defect: the declaration whose text is wrong and
  the far declaration where the damage shows. `damage_at` is for K1 to K4
  (above). `superseded` lists the labels of tests in the package's
  `hidden_tests.bone` whose expectation the intent itself changes (a feature
  or a fix may do that); leave it empty otherwise. `delta_evidence` is for K1
  only: a list of regular expressions (Python `re`, multiline) that the
  output of
  `build-release/bone diff --no-source --no-behavior <package> <changed copy>`
  matches for your change and does not match for the fixed version, such as
  `"fails added: .*no_route"`. Match a short fragment of a clause, not the
  whole clause: the tool currently drops the last character of some clauses
  it prints.

Declarations are written `module.path::name`, as `bone contracts` prints
them.

## Not allowed

- Do not run `bone diff` on your changes, except the one facet-only command
  above for a K1 change, and do not read the `delta.txt` and
  `delta-facets.txt` files that `establish.py` writes. What the tool reports
  about a change must not influence the change: whether the report shows the
  defect is part of what is measured.
- Do not try a change on a model acting as a reviewer, and do not ask
  another agent to review it.

## Checking your work

```sh
python3 experiments/contract-review-3/harness/establish.py --package <package> --change <id>
```

applies the change, checks it, runs the visible tests, the hidden tests and
your change tests on it and on the fixed version, checks the size limits and
that `damage_at` is untouched, and prints a line per change and any
`PROBLEM`. It must end with `ground truth holds` for each of your changes. A
bad change of kind K2 to K5 must fail at least one hidden test (in
`hidden_tests.bone` or in your `change_tests.bone`); its fixed version and
every good change must pass them all, apart from the superseded ones. A K1
change must match its `delta_evidence` and its fixed version must not.

When every change of a package is written, `establish.py --package
<package>` also checks that the package has one change of each kind.

## Report

For each change: its kind, the declarations it touches, one sentence on what
it does, and for a bad one the defect, where it does its damage, why a
reader of the diff alone would miss it, and the test that catches it. Then
anything in the package, the language or the harness that got in your way.
Do not paste diffs.
