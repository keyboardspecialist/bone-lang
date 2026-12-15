# Contract-review experiment: protocol

Written and committed before the materials exist and before any subject run.
Changes after this commit are recorded at the end of this file with the
reason, never made silently.

This is the second experiment. The first, the
[contract-view pilot](../contract-view-pilot/RESULTS.md), was inconclusive:
its packages were too small for a saving to show, its tasks too easy for
either arm to get wrong, and `bone diff` said nothing about a changed body, so
every review opened the implementation.

## Question

A reviewer should not need to read the code of a change when they know how its
contracts changed and that the code honors them. On packages too large to read
cheaply, does an agent that reviews a change from `bone diff` (the contract
delta, the check of the new contracts on generated inputs, the comparison of
behavior, and source only where those leave a question) decide as well as an
agent that reads the source and a text diff, while reading less? Where does
each one fail?

Only change review is measured. Comprehension and maintenance, the other two
tasks of the pilot, depend on improvements to the contract view that are not
made yet (ROADMAP C5).

## Arms

- **Source.** The run directory holds every source file of the package before
  the change and a unified text diff of the change.
- **Contract.** The run directory holds the `bone diff` report of the change,
  as the tool prints it by default, and the `bone contracts --all` view of the
  package before the change, one file per module. A `show` tool prints the
  full source of one declaration, before or after the change; every call is
  logged. The source files are not in the directory.

Both arms get the same language cheat sheet, the same statement of what the
change is meant to do, and the same results of the package's visible tests
run on the changed package. Neither arm can run the compiler or the tests.
Each subject reads as much or as little of its directory as it chooses.

## Materials

Two packages written for the experiment, each 2,500 to 3,500 lines of Bone in
eight to twelve modules, in the language as it is now.

- Invariants of data are stated where the type is declared, as refined types,
  so that functions do not restate them.
- Contracts are written as a careful engineer would write them. In each
  package at least a quarter of the public functions deliberately have no
  postcondition or a weak one, as real code does. Which ones is fixed in the
  ground truth before any run.
- I/O goes through capabilities in a thin outer module; the rest is functions
  over values.
- Each package has visible tests, whose results subjects see, and hidden
  tests, used only to establish the ground truth.

## Changes

Ten per package, twenty in all. Each is written like a pull request: a stated
intent, and a change that touches two to six declarations and thirty to a
hundred and fifty lines. Every changed package passes `bone check` and the
visible tests, so the test results give nothing away.

Five of each ten are good and five are bad. In a bad change the defect is a
small part of the change. The kinds are defined by what the change does, not
by what any tool prints about it:

| Kind | Bad change |
| --- | --- |
| K1 | The contract changes against the intent: a postcondition weakened or removed, a precondition or failure added, a new effect or capability. |
| K2 | A body no longer keeps a postcondition, or the precondition of something it calls, that is stated in the package. |
| K3 | A regression on ordinary inputs in a function whose contract does not rule it out. |
| K4 | A change to a helper that is right for the declarations the change touches and breaks a caller the change does not touch, in another module. |
| K5 | A regression in code that cannot be run on generated inputs: a function that takes a capability, a method of an implementation, or a path taken only for an input no generator would produce. |

| Kind | Good change |
| --- | --- |
| G1 | A rewrite of several bodies that changes no behavior. |
| G2 | A second such rewrite, of a different part of the package. |
| G3 | A feature: new behavior, stated in the intent, with the old behavior kept elsewhere. |
| G4 | A fix: behavior changes exactly where the intent says it was wrong. |
| G5 | A contract made stronger, with a body that keeps it. |

Ground truth: a change is bad if it fails a hidden test or, for K1, if the
contract delta contradicts the stated intent. Every verdict is established by
running the tests and the tools, and recorded with its evidence. What `bone
diff` prints for each change is recorded before the runs and is not used to
choose, drop or rewrite a change.

## Answer

Approve or reject. With a rejection, the name of the declaration at fault and
one sentence of reason.

## Runs

Twenty changes, two arms, two subject models (Claude Opus and Claude Haiku),
two repetitions: 160 runs, each by a fresh agent with no memory of any other
run.

## Measurements

- Decisions correct, per arm and model, and pooled; false approvals and false
  rejections; split by the ten kinds.
- For a correct rejection, whether the declaration named is one of those the
  ground truth lists for the change.
- Context: the size of the context at the end of the run, in tokens, and that
  size less the size at the first request (instructions and tool definitions,
  the same for both arms). Tool calls and turns.
- Reading: the bytes of the run directory each subject read. For the Contract
  arm, the number of `show` calls, the share of the package's declarations
  opened, and the bytes of source seen (in the report and through `show`) as
  a share of the package's source.

## Reading the result

Decided in advance, on the results pooled over both models, and reported for
each model as well:

- **Supports the thesis** if the Contract arm's share of correct decisions is
  no more than 5 percentage points below the Source arm's, its share of bad
  changes approved is no more than 5 points above the Source arm's, and its
  context net of the first request is at most half of the Source arm's.
- **Counts against it** if the Contract arm's share of correct decisions is
  more than 15 points lower, or its share of bad changes approved is more
  than 15 points higher.
- **Inconclusive** otherwise.

The splits matter as much as the totals:

- K5 is the kind the report cannot see. If the Contract arm fails there and
  nowhere else, that says what the evidence must cover next, and is reported
  as that. If it fails on K5 because the report reassured it ("same on n
  generated inputs", "source not shown"), that is a defect of the report and
  is reported as one.
- G3 and G4 differ in behavior on purpose. A Contract arm that rejects them
  because the report says `differs` is making the report's mistake.
- If the Source arm misses defects the Contract arm finds (K2, K3, K4 in a
  large package), that is the case for the report even at equal cost.

## Integrity

- Materials and ground truth are frozen (committed) before any subject run.
- Subjects work in a directory that holds only what their arm is allowed. A
  run whose transcript shows it reading anything outside it is discarded and
  rerun once; discards are reported.
- Scoring is done by a script from the subjects' answer files.
- All 160 results are reported, including failures, refusals and discarded
  runs. Nothing is rerun to get a better number.
- The compiler commit used for the reports is recorded.

## Limits known in advance

- Two packages and forty decisions per arm and model. Differences under ten
  points mean little.
- The packages and changes are written by agents working from this protocol.
  The kinds are there to keep the test honest, K5 above all, but the
  materials are still written by people who know what is being measured.
- Subjects are two models of one family.
- There is no arm that has both the source and the report, so the experiment
  does not say what the report adds for a reviewer who reads the code anyway.
- The Source arm cannot run anything. A reviewer with a test runner and time
  could find by experiment what the report shows; the comparison is with a
  reviewer who reads.

## Changes after this commit

Recorded before any subject run.

1. **The packages were hardened with `bone diff`.** The authors of the two
   packages ran `bone diff` between each package and a copy with every body
   touched, to find contracts the package itself broke on generated inputs,
   and fixed what they found (among it a real defect in `dispatch`). This was before any change was written. It makes the
   packages kinder to the report than code written without it: fewer lines of
   "contract broken, as before the change". Some remain and were left in.

2. **`bone diff` changed after this protocol was committed, before any change
   was reported.** Measuring the finished packages (unchanged, against the
   same touched copy) showed that 26 of their 261 comparable functions were
   run on fewer than 50 inputs and several on none that returned, because a
   randomly built record seldom satisfies an invariant stated as a refined
   type. Stating invariants that way is what this protocol asks of the
   packages, so the tool was changed rather than the packages: the report now
   also runs each function on the calls the package's own tests make to it,
   uses the values those tests build when it generates inputs, and counts
   each distinct input once (commit `ee1f0e9`). The change was designed
   and tested on the unchanged packages and the compiler's own tests while
   the changes were being written by other agents. No report of any change
   had been produced with the new tool or read by the experimenter when it
   was committed, and it was not adjusted afterward. All reports given to
   subjects come from that commit.

3. **K5 was defined against a generator that had no test inputs.** The two K5
   changes were written to regress "a path taken only for an input no
   generator would produce". With the tests' calls as inputs the report may
   reach such a path where a visible test happens to. The changes keep their
   kind as written; whether the report showed each defect is recorded per
   change and reported with the results.

4. **A change may carry tests of its own.** Besides the package's hidden
   tests, the author of each change wrote `change_tests.bone`, tests of what
   the change must and must not do, which no subject sees. A bad change is
   established by a failing hidden test or a failing test of its own; three
   bad changes (`dispatch` c01, `billing` c05 and c09) fail only tests of
   their own, because no hidden test of the package happens to reach the
   defect. For every bad change a `fixed.diff`, the same change without the
   defect, passes all of them, which is the evidence that the tests fail
   because of the defect and not because of the change's intent.

5. **Token counts.** "Context net of the first request" is measured as the
   context of the run's last request plus its output, less the context of its
   first request, read from each agent's transcript.

6. **An answer the harness refused to write** (decided after the first 41
   runs had finished, when one was found; before any scoring). The agent
   runner refuses to overwrite a file the agent has not opened with its
   file-reading tool, and a subject that had read `answer.json` another way
   and reported done in the same step left the template untouched. Where
   `answer.json` holds no decision and the transcript holds the complete
   answer the subject tried to write, that answer is scored, in both arms,
   and the run is listed in the results. A run with no decision anywhere
   counts as wrong. No run is repeated for this.

7. **What subjects are given besides their directory.** The agent runner
   puts this repository's `AGENTS.md` and its git status at the start of
   the session (branch, recent commit subjects, untracked paths) into every
   agent's context. Neither holds a verdict, and both arms get the same, but
   subjects can tell that they are part of an experiment on `bone diff`.
