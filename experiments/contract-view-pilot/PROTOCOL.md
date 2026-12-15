# Contract-view pilot: protocol

Written and committed before any subject run. Changes after the first run are
recorded at the end of this file with the reason, never made silently.

## Question

Can an agent do maintenance work on a Bone program from its contract view — the
output of `bone contracts`, plus `bone diff` for changes — as well as an agent
that reads the full source, while using less context? And how often does it
have to open an implementation anyway?

## Arms

- **Source.** The agent is given every source file of the package.
- **Contract.** The agent is given the `bone contracts` view of the package. It
  may open the full source of any single declaration with a `show` tool (a
  wrapper around `bone show`), and every such call is logged. It is not given
  the source files.

Both arms get the same language cheat sheet (Bone has no training data), the
same task statement, and the same results of the package's visible tests.

## Materials

Three packages written for the pilot, each 250–450 lines of Bone in two to four
modules, using the language as it is now (records, enums, lists, maps, `for`,
failure as an effect, contracts with quantifiers, capabilities for I/O).

- Contracts are written as a careful engineer would write them, not as a
  showcase. In each package at least two public functions deliberately have a
  weak or missing postcondition, as real code does. Which ones is fixed in the
  ground truth before any run, so results can be split by contract strength.
- Each package has visible tests, given to subjects, and hidden tests, used
  only for scoring.

## Tasks

Per package:

1. **Comprehension (10 questions, one run per arm).** Each has one checkable
   answer, established by running the program. Five are answerable from the
   contract view alone; five depend on implementation detail. Subjects are not
   told which is which.
2. **Change review (6 changes, one run per change per arm).** Each is a
   candidate change with a stated intent. The subject answers approve or
   reject, with one sentence of reason.
   - Three changes are good. Three are bad: one whose defect shows in the
     contract delta (a weakened contract, a new effect or authority, a changed
     signature), one whose defect is caught by a run-time contract check in the
     visible tests, and one that is a pure behavior regression that neither the
     contracts nor the visible tests reveal.
   - The Source arm sees the full pre-change source and a text diff. The
     Contract arm sees the pre-change contract view and the `bone diff` report,
     and may `show` declarations in either version.
   - Ground truth: a change is bad if it violates its stated intent or fails
     the hidden tests.
3. **Maintenance (2 tasks, one run per task per arm).** A small specified
   change to implement. The Source arm edits the files. The Contract arm
   submits a `bone patch` file. Success means the package checks, the visible
   tests pass and the hidden tests pass.

That is 9 runs per package per arm, 54 runs in all, each by a fresh agent with
no memory of any other run. Subjects are Claude Opus agents. One repetition per
cell in this pilot.

## Measurements

- Comprehension: fraction correct, overall and split by answerable-from-contract
  versus implementation-dependent.
- Review: fraction correct; false approvals and false rejections; split by the
  three kinds of bad change.
- Maintenance: successes out of attempts.
- Cost: tokens used by each run, and the size in bytes of what each arm was
  given.
- Implementation views (Contract arm): number of `show` calls per run, the
  fraction of runs with at least one, and the share of the package's
  declarations opened.

## Reading the result

Decided in advance:

- **Supports the thesis** if the Contract arm's accuracy is within 5 percentage
  points of the Source arm's on comprehension and on review, its maintenance
  success is no more than one task lower, and it uses at most 60% of the
  Source arm's tokens.
- **Counts against it** if the Contract arm's accuracy on comprehension or
  review is more than 15 points lower.
- **Inconclusive** otherwise.

The split results matter as much as the totals. If the Contract arm fails
exactly where contracts are weak or where a regression is invisible to them,
that says what has to improve (contract strength, contract-driven testing)
rather than that the idea is wrong; it is reported as such, not explained away.

## Integrity

- Materials and ground truth are written by one agent and frozen (committed)
  before any subject run. Every ground-truth answer is established by running
  the compiler or the program, not by the author's opinion.
- Subjects work in a directory that contains only what their arm is allowed.
  A subject that reads anything outside it has its run discarded and rerun
  once; discards are reported.
- Scoring is done by a script from the subjects' answer files.
- All 54 results are reported, including failures, refusals and discarded
  runs. Nothing is rerun to get a better number.

## Limits known in advance

- Three packages and one repetition per cell is a pilot. Differences of a few
  points mean nothing; only large effects are readable.
- The packages are written by an agent that knows the hypothesis. The
  deliberately weak contracts and the invisible-regression changes are there
  to keep the test honest, but the materials are still friendly ground.
- Subjects are one model. A weaker or stronger model may behave differently.
- The programs are small. Nothing here says how the result scales.

## Changes after the first run

None.
