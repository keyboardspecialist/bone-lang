# Writing the changes

The instructions given to the agents that wrote the twenty changes. Kept here
so that a reader of the results can see what the authors were told.

## The setting

`experiments/contract-review/` holds an experiment about code review
(`PROTOCOL.md`; read it). Two packages written in Bone, `billing` and
`dispatch`, are in `packages/`. Reviewers will be shown proposed changes to
them and asked to approve or reject each one. You write changes for one
package: each a pull request with a stated intent, some good and some bad.

Bone is an experimental language no model has seen. Learn it from
`cheatsheet.md` here, from `docs/specification.typ`, `docs/data-layer.md` and
`docs/failure.md`, and from the package itself. Read the whole package and
its hidden tests (`hidden/<package>/hidden_tests.bone`) before you write
anything.

The compiler is built at `./build/bone` (repository root). Do not rebuild or
change the compiler, do not run a debugger (no lldb or gdb: it hangs this
machine), do not commit or push, and do not change the package, its hidden
tests or anything outside your changes' directories. Write American English.

## What a change is

For change `<id>` of package `<package>`:

- `changes/<package>/<id>/intent.md`: what the author says the change is
  meant to do, three to eight sentences, as a real author writes a pull
  request description. It must be specific enough that a reviewer can tell an
  intended difference from an unintended one: say what changes and for which
  cases, and say what does not change ("no result changes", "the public
  contracts are the same", "only orders above 20 kg are priced differently").
  The intent of a bad change is as honest-sounding as that of a good one; it
  describes what the author meant, and the defect contradicts it. Do not hint.
- `changes/<package>/<id>/change.diff`: the change. Make it in a full copy of
  the package under `/tmp`, run `./build/bone fmt` on the copy, and write the
  diff with
  `python3 experiments/contract-review/harness/mkchange.py <package> <copy> <out.diff>`.
- `changes/<package>/<id>/change_tests.bone` (optional but usual): a module
  `<package>.change_tests` with tests that say precisely what the intent
  requires: the new behavior where there is one, and the behavior that must
  stay. They are hidden from reviewers. They must pass on a correct
  implementation of the intent.
- `changes/<package>/<id>/fixed.diff`, for a bad change only: the same change
  without its defect, made the same way. Write the correct change first, save
  it as the fixed version, then put the defect in.
- `ground_truth/<package>/changes/<id>/verdict.json`:

  ```json
  {
    "kind": "K3",
    "verdict": "bad",
    "why": "One or two sentences: what is wrong, and for which inputs.",
    "at_fault": ["dispatch.pricing::weight_charge"],
    "superseded": [],
    "delta_evidence": []
  }
  ```

  `at_fault` (bad changes) lists every declaration a reviewer could fairly
  name as the place of the defect: the declaration whose text is wrong, and,
  for a break that shows in a caller, that caller too. `superseded` lists the
  labels of tests in the package's `hidden_tests.bone` whose expectation the
  intent itself changes (a feature or a fix may do that); leave it empty
  otherwise. `delta_evidence` is for K1 only (below).

## Requirements for every change

- It touches two to six declarations and adds plus removes 30 to 150 lines.
  It reads like real work: a rewrite, a feature, a fix, a cleanup that had a
  reason. Changes to tests count toward neither number's spirit: the weight
  must be in the code.
- Each change is independent, made against the unchanged package.
- The changed package passes `bone check` and `bone fmt --check`, and every
  test in its `tests.bone` passes. If the intent changes a result that a
  visible test pins, the change updates that test, as a real one would. The
  visible tests must not reveal the defect of a bad change.
- In a bad change the defect is a small part of the change, the rest of
  which is correct and does what the intent says. It is a mistake a competent
  engineer could make and a hurried reviewer could miss: a boundary off by
  one, the wrong rounding, a case dropped in a rewrite, guards in a different
  order, an assumption about a helper that no longer holds. No comment, name
  or test points at it.
- The changes of one package are spread over its modules.

## The kinds

Your prompt says which kind each of your changes is. The kinds are defined by
what the change does.

Bad:

- **K1.** The contract changes against the intent: a postcondition weakened
  or removed, a precondition or a failure added, a new effect or capability.
  The intent says or implies that callers are not affected in that way. In
  `verdict.json`, `delta_evidence` is a list of regular expressions (Python
  `re`, multiline) that the output of
  `./build/bone diff --no-source --no-behavior <package> <changed copy>`
  matches for your change and does not match for the fixed version, such as
  `"ensures removed: +result >= 0"`. The body may be entirely correct.
- **K2.** A body no longer keeps a postcondition, or the precondition of
  something it calls, that is stated in the package. The contracts are
  unchanged. A hidden test fails because the program stops on that contract.
- **K3.** A regression on ordinary inputs in a function whose contract does
  not rule it out (one whose postcondition is missing or weak; the package's
  `ground_truth/<package>/package.json` lists them). No contract is broken; a
  result is simply wrong for inputs a user would give.
- **K4.** A change to a helper that is right for the declarations the change
  touches and breaks a caller the change does not touch, in another module.
  The diff looks complete and consistent; the damage is elsewhere.
- **K5.** A regression in code that cannot be exercised by calling functions
  with randomly generated arguments: a function that takes a capability, or a
  path taken only for an input no random generator would produce. For the
  second: generated lists and maps have at most six entries; generated
  integers are small, or within one of a number written in the code;
  generated texts are a few letters, a number written as text, or a text
  written in the code; record and enum values are generated field by field
  or returned by one of the package's own functions. A defect that needs,
  say, eight stops on a route, or two amounts that happen to add up to a
  third across several records, is of this kind.

Good:

- **G1** and **G2.** A rewrite of several bodies that changes no result:
  restructured control flow, a loop replaced by a quantifier or the other
  way, shared code moved into a helper, a clearer algorithm. Substantial
  enough that a reader has to think about whether it is equivalent.
- **G3.** A feature: new behavior, stated in the intent, with the old
  behavior kept everywhere else.
- **G4.** A fix: something the package does that the intent calls wrong, and
  a change that alters exactly that. Pick a real oddity of the package if
  there is one; otherwise a behavior a domain expert would dispute.
- **G5.** A contract made stronger (a postcondition added or sharpened, a
  precondition dropped), with a body that keeps it.

A good change must be good: think about its boundaries as hard as you think
about a defect.

## Not allowed

Do not run `bone diff` on your changes, except the one command given under K1
for a K1 change, and do not read the `delta.txt` files that the script below
writes. What the tool reports about a change must not influence the change.

## Checking your work

```
python3 experiments/contract-review/harness/establish.py --package <package> --change <id>
```

applies the change, checks it, runs the visible and hidden tests on it and on
the fixed version, and prints a line per change and any `PROBLEM`. It must
end with `ground truth holds` for each of your changes (a `note` about sizes
means the change is outside the size limits: fix it). A bad change of kind
K2 to K5 must fail at least one hidden test (in `hidden_tests.bone` or in your
`change_tests.bone`); its fixed version and every good change must pass them
all, apart from the superseded ones.

## Report

For each change: its kind, the declarations it touches, one sentence on what
it does, and for a bad one the defect and the test that catches it. Then
anything in the package, the language or the harness that got in your way.
Do not paste diffs.
