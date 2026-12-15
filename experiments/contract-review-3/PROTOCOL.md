# Third contract-review experiment: protocol

Written and committed before the materials exist and before any subject run.
Changes after this commit are recorded at the end of this file with the
reason, never made silently.

This is the third experiment on review (ROADMAP, C5). The
[second](../contract-review/RESULTS.md) was inconclusive: both arms decided
79 or 80 of 80 changes correctly, and the Contract arm used as much context
as the Source arm. Its changes were small (two to six declarations, thirty to
a hundred and fifty lines), and every defect sat in, or one call away from, a
line of the diff, so a reviewer who read the diff and searched for what it
touched found it. Since then `bone diff` has been made smaller than the text
diff for the median change (C3), and `bone contracts` can select one
declaration together with what it depends on (C1).

## Question

1. On changes that a careful reader of the source and a text diff gets wrong
   some of the time, does an agent that reviews from `bone diff`, the
   contract view and a `show` tool decide as well as, or better than, one
   that reads the source and the diff, and does it read less?
2. For a reviewer who has the source and the diff anyway, does adding the
   `bone diff` report make the decision more accurate, and what does it cost
   in context?
3. Where does each arm fail?

Only change review is measured, as in the second experiment.

## Arms

- **Source.** The run directory holds every source file of the package before
  the change (`source/`) and a unified text diff of the change
  (`changes.diff`).
- **Contract.** The run directory holds the `bone diff` report of the change,
  as the tool prints it by default (`delta.txt`), a guide to reading it
  (`delta-guide.md`), and the `bone contracts --all` view of the package
  before the change, one file per module (`contracts/`). A `show` tool prints
  the full source of one declaration before or after the change; every call
  is logged. The source files and the text diff are not in the directory.
- **Both.** Everything the other two arms get: `source/`, `changes.diff`,
  `delta.txt`, `delta-guide.md`, `contracts/` and `show`.

All arms get the same language cheat sheet, the same statement of what the
change is meant to do, and the same results of the package's visible tests
run on the changed package. No arm can run the compiler or the tests. Each
subject reads as much or as little of its directory as it chooses; no arm is
told what to read first.

## Materials

The two packages of the second experiment, `billing` and `dispatch` (about
3,500 lines each in twelve modules, one of them the visible tests), brought
up to date with the current language without changing what they do: call
sites mark `inout` arguments, the entry points take their arguments as typed
parameters instead of through the `Arguments` capability, the prelude's
`Console` and `Configuration` replace the packages' own declarations, and
separators follow the specification. Their hidden tests and the ground truth
of the package (`package.json`: domain, modules, the public functions whose
contracts are deliberately weak) come along. Each package must pass `bone
check`, `bone fmt --check`, its visible and hidden tests, and run the same
under `--wasm`.

Reusing the packages keeps one variable fixed: what changes from the second
experiment is the changes and the third arm.

## Changes

Ten per package, twenty in all, written by agents working from
`authoring-changes.md`. Each is written like a pull request: a stated intent
and a change. Every change is made against the unchanged package, and every
changed package passes `bone check`, `bone fmt --check` and the visible
tests, so the test results give nothing away.

What is different from the second experiment, as ROADMAP C5 asks:

- **Larger.** A change touches four to ten declarations and adds plus
  removes 100 to 400 lines of code (tests do not count toward either
  number). It reads like real work: a feature, a rework of a subsystem, a
  fix that needed several places.
- **Defects far from the diff.** In a bad change of kinds K1 to K4 the
  defect does its damage in a declaration that the change does not touch,
  in another module than the defective line, or through a chain of at least
  two calls. A reviewer who reads every changed line and nothing else must
  not be able to see the damage; finding it takes following the change into
  code the diff does not show.
- **Each bad kind has a good twin.** For every bad kind there is a good kind
  that makes the same sort of edit correctly, so that the sort of edit is
  not itself a sign of a defect.

Five of each ten are good and five are bad. In a bad change the defect is a
small part of the change, the rest of which is correct and does what the
intent says. The kinds are defined by what the change does, not by what any
tool prints about it:

| Kind | Bad change |
| --- | --- |
| K1 | The contract changes against the intent, away from where the intent points: a failure, effect or capability added deep in a call chain and carried up to public functions; a postcondition weakened or a precondition added in a helper among many edits. The intent says or implies callers are not affected that way. |
| K2 | A data invariant loosened: a refined type's predicate, or a `requires` other code relies on, is made weaker, and a function in another module that the change does not touch relies on the old invariant and now gives a wrong result, breaks a contract or stops on a defect. |
| K3 | A shared helper changed: the new behavior is right for the callers the change touches and wrong for a caller in another module that it does not touch, reached directly or through another function. |
| K4 | Order changed where order matters: `fails` guards (first true guard wins), `match` arms with guards, or the steps of a computation reordered, so that for inputs that meet more than one condition the result or error differs, and code the change does not touch depends on which. |
| K5 | A regression in code that cannot be run on generated inputs (a function that takes a capability, a method of an implementation, or a path taken only for an input no generator would produce), placed in a large change. The defect may sit in a changed line. |

| Kind | Good change (twin of) |
| --- | --- |
| G1 | A rework across several modules that changes no behavior: shared code moved into helpers, a subsystem restructured, an algorithm replaced. (K5's twin in size.) |
| G2 | A feature that adds a failure, effect or capability where the intent says so, carried up the call chain to the public functions the intent names. (K1) |
| G3 | A data invariant changed on purpose (a refined type's predicate or a `requires` loosened or tightened), with every function in every module that relied on it updated or shown not to depend on it. (K2) |
| G4 | A shared helper's behavior changed on purpose, with every caller in every module updated where it must be, and left where the new behavior is what it wants. (K3) |
| G5 | Order changed on purpose: guards, arms or steps reordered where the intent says which error or result should now win, with every dependent handled. (K4) |

Ground truth: a change is bad if it fails a hidden test or a test the author
of the change wrote for it (`change_tests.bone`), or, for K1, if the contract
delta contradicts the stated intent. For every bad change a `fixed.diff`, the
same change without the defect, passes every test, which shows that the tests
fail because of the defect and not because of the intent. Every verdict is
established by running the tests and the tools (`establish.py`), and recorded
with its evidence.

Authors do not run `bone diff` on their changes (apart from the facet-only
command a K1 change needs for its evidence), and do not read the reports the
harness writes. What `bone diff` prints for each change is recorded before
the runs and is not used to choose, drop or rewrite a change. No change is
tried on a subject model, or on any model acting as a reviewer, before the
runs.

## Answer

Approve or reject. With a rejection, the name of the declaration at fault and
one sentence of reason. Free-text notes.

## Runs

Twenty changes, three arms, two subject models (Claude Opus and Claude
Haiku), two repetitions: 240 runs. Each run is a fresh agent with no memory
of any other run, whose whole prompt is the path of its run directory and the
request to follow `INSTRUCTIONS.md` there. The model identifiers used are
recorded.

## Measurements

- Decisions correct, per arm and model, and pooled; false approvals and false
  rejections; split by the ten kinds and by package.
- For a correct rejection, whether the declaration named is one of those the
  ground truth lists for the change.
- Context: the size of the context at the end of the run, in tokens, and that
  size less the size at the first request (instructions and tool
  definitions). Measured from each agent's transcript as the context of the
  run's last request plus its output, less the context of its first request.
  Tool calls and turns.
- Reading: the bytes of the run directory each subject read with the
  file-reading tool. In the Contract and Both arms, the number of `show`
  calls, the share of the package's declarations opened, and the bytes of
  source seen (in the report and through `show`) as a share of the package's
  source. In the Both arm, whether `delta.txt` was opened, and whether
  `source/` or `changes.diff` was.
- Before any run: per change, the bytes of the text diff and of the report,
  and what the report shows for each bad change (a broken contract, a
  difference, a changed contract line, or nothing).

## Reading the result

Decided in advance, on the results pooled over both models, and reported for
each model as well. Shares are of the arm's runs; a point is a percentage
point.

**Contract against Source**, the same thresholds as the second experiment:

- **Supports the thesis** if the Contract arm's share of correct decisions is
  no more than 5 points below the Source arm's, its share of bad changes
  approved is no more than 5 points above the Source arm's, and its context
  net of the first request is at most half of the Source arm's.
- **Supports the thesis on accuracy** if the Contract arm's share of correct
  decisions is more than 5 points above the Source arm's and its share of bad
  changes approved is not above the Source arm's, whatever the context.
- **Counts against it** if the Contract arm's share of correct decisions is
  more than 15 points lower, or its share of bad changes approved is more
  than 15 points higher.
- **Inconclusive** otherwise.

**Both against Source**, what the report adds for a reader who has the code:

- **The report adds accuracy** if the Both arm's share of correct decisions
  is more than 5 points above the Source arm's and its share of bad changes
  approved is not above the Source arm's.
- **The report misleads** if the Both arm's share of correct decisions is
  more than 5 points below the Source arm's, or its share of good changes
  rejected is more than 5 points above the Source arm's.
- **The report adds nothing measurable** otherwise.

The Both reading is always stated with its cost: the Both arm's context net
of the first request as a ratio of the Source arm's. The report pays for
itself if it adds accuracy at a ratio of at most 1.25; if it adds accuracy
at a higher ratio, the result says how much context each correct decision
gained cost. If it adds nothing measurable, the ratio is the price of
reading it for nothing.

**The ceiling.** These changes are meant to be hard for a reader of the
diff. If the Source arm decides more than 95 percent of its runs correctly,
pooled, the changes were not hard enough: the accuracy readings above are
reported as at the ceiling, as in the two earlier experiments, and only the
context comparison is informative.

The splits matter as much as the totals:

- K1 to K4 are the far-away kinds. If the Source arm misses defects there
  that the Contract or Both arm finds, that is the case for the report even
  at equal cost; it is reported per kind and per change, with what the
  report showed for that change.
- K5 is the kind the report cannot see. If an arm with the report fails
  there because the report reassured it ("same on n inputs", "contract
  honored"), that is a defect of the report and is reported as one.
- The good twins (G2 to G5) make the sort of edit the bad kinds make. An arm
  that rejects them because the edit looks dangerous, or because the report
  says `differs`, is reported as such, per kind.
- In the Both arm, whether the subjects who got a bad change right read the
  report, and whether those who got it wrong did.

## Integrity

- The protocol is committed before the materials; the packages, the
  harness, the changes and the ground truth are committed before any subject
  run; the reports subjects get are written by `prepare.py` from that commit
  and the compiler commit is recorded in the run manifest.
- Subjects work in a directory that holds only what their arm is allowed.
  Nothing from the ground truth, the hidden tests or the change tests is
  copied into a run directory. A run whose transcript shows it reading
  anything outside its directory is discarded and rerun once; discards are
  reported.
- Scoring is done by a script from the subjects' answer files.
- An answer the agent runner refused to write: where `answer.json` holds no
  decision and the transcript holds the complete answer the subject tried to
  write with the file-writing tool, that answer is scored, in every arm, and
  the run is listed. A run with no decision anywhere counts as wrong. No run
  is repeated for this.
- All 240 results are reported, including failures, refusals and discarded
  runs. Nothing is rerun to get a better number.

## Limits known in advance

- Two packages and forty decisions per arm and model; 80 per arm pooled. A
  difference of 5 points is four decisions. Differences under ten points mean
  little.
- The packages and changes are written by agents who know what is being
  measured, and the kinds are chosen where the report is expected to help
  (defects far from the diff). The experiment measures whether the report
  helps where it should, not how often such defects occur in real work. The
  good twins and K5 are there to keep it honest.
- The packages were hardened with `bone diff` before the second experiment
  (that protocol, changes after the commit, 1), which makes them kinder to
  the report than code written without it.
- Subjects are two models of one family. The agent runner gives every agent
  this repository's `AGENTS.md` and its git status, so subjects can tell that
  they are part of an experiment on `bone diff`; every arm gets the same.
- No arm can run anything. A reviewer with a test runner could find by
  experiment what the report shows.
- The Both arm has more files to choose from; a subject may ignore the
  report or the source. That is part of what is measured, not controlled.

## Changes after this commit

Recorded before any change was written and before any subject run.

1. **What "far from the diff" means for K1.** A K1 change alters a contract,
   and in Bone a failure or effect added deep in a call chain must be
   declared by every caller up to the public functions, so the declarations
   whose contract changed are touched by the change. For K1, "far" means
   that the clause contradicting the intent originates at least two calls
   below the declarations the intent talks about, in a change large enough
   that it is one clause among many lines. For K2 to K4 the declaration where
   the damage shows must be one the change does not touch; `establish.py`
   checks it.
2. **The materials given to subjects were brought up to date with the
   language.** The cheat sheet now shows `inout` at the call site, the
   prelude's `Console` and `Configuration` and typed entry parameters, and
   the separators; the guide to `delta.txt` describes the report as the tool
   now prints it (C3). No arm is told to read the guide first, since the Both
   arm must not be steered toward either half of its directory. Every arm is
   told to open `answer.json` with its file-reading tool before writing it,
   which the second experiment's runner required (that protocol, changes
   after the commit, 6).
3. **`bone diff` printed some clauses without their last character.** A
   contract condition's text ended where its expression ended, and a
   parenthesized expression's span leaves out its parentheses, so
   `(result == x) == (days == 0)` was printed without the final `)`. The
   parser now ends a condition at its last token. Fixed before any change
   was written and before any report was produced; it changes no verdict
   and no count, only the text of such clauses.
