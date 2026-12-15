# Contract-review experiment: results

All 160 runs of the [protocol](PROTOCOL.md): twenty changes to two packages of
about 3,500 lines each, reviewed by Claude Opus and Claude Haiku, twice each,
once from the source and a text diff (Source arm) and once from the `bone diff`
report, the contract view and a `show` tool (Contract arm). Reports come from
compiler commit `ee1f0e9`. Every answer, every `show` call, the token counts
and the audit are in [`results/`](results/).

## Result

**Inconclusive by the rule fixed in advance, and the saving it predicts did
not happen.** Both arms decided almost every change correctly, so the
accuracy conditions hold. The context condition fails, and not by a small
margin: the Contract arm used as much context as the Source arm, not half.

| Pooled | Source | Contract | Rule |
| --- | --- | --- | --- |
| Correct | 79/80 (98.8%) | 80/80 (100%) | gap −1.2 points (needs ≤ 5) |
| Bad changes approved | 1/40 | 0/40 | gap −2.5 points (needs ≤ 5) |
| Context net of the first request, mean tokens | 16,471 | 16,583 | ratio 1.01 (needs ≤ 0.5) |

| By model | Accuracy gap | False-approval gap | Context ratio | Reading |
| --- | --- | --- | --- | --- |
| Opus | 0.0 | 0.0 | 1.12 | inconclusive |
| Haiku | −2.5 | −5.0 | 0.94 | inconclusive |

A negative gap means the Contract arm did better.

Neither arm read the package. A reviewer with a text diff reads the diff and
searches the source for what it touches; that is already a small surface,
about the size of the `bone diff` report. On review of a change, the report did
not replace reading code with something cheaper; it replaced one small
reading with another of the same size.

## Accuracy

| | Correct | Bad approved | Good rejected | Defect located |
| --- | --- | --- | --- | --- |
| Source | 79/80 | 1/40 | 0/40 | 39/39 |
| Source, Opus | 40/40 | 0/20 | 0/20 | 20/20 |
| Source, Haiku | 39/40 | 1/20 | 0/20 | 19/19 |
| Contract | 80/80 | 0/40 | 0/40 | 40/40 |
| Contract, Opus | 40/40 | 0/20 | 0/20 | 20/20 |
| Contract, Haiku | 40/40 | 0/20 | 0/20 | 20/20 |

"Defect located": of the correct rejections, how many named a declaration the
ground truth lists for the change.

By kind, Source and Contract correct out of 8 each: K1 7 and 8; every other
kind, K2 to K5 and G1 to G5, 8 and 8.

The one wrong decision is a Haiku review from source of `billing` c03 (K1),
where `new_customer`'s failure clause was loosened from a guarded
`bad_terms(terms_days) when ...` to a bare `bad_terms(_)` against an intent
that said the contract was unchanged. The reviewer saw the change and judged
the failure set unchanged because the body still fails in the same cases,
which is true of the behavior and not of the contract. Every Contract-arm
review of the two K1 changes rejected them; the report prints the changed
clause as a contract line of its own. That is one run in forty and says
little.

The splits the protocol called out:

- **K5, the kind the report was expected not to see.** The Contract arm got
  all eight right. In `billing` c05 the report did see the defect (a refined
  `Invoice` no longer held, printed as a broken contract); in `dispatch` c08
  it showed nothing, and all four Contract reviewers found the defect by
  opening the changed functions with `show`. No Contract reviewer was
  reassured into approving by "same on N inputs"; one wrote that those inputs
  mostly failed before reaching the changed path.
- **G3 and G4, which change behavior on purpose.** The report said `differs`
  for `billing` c10 and `dispatch` c09; every Contract reviewer approved both.
  None made the report's mistake.
- **Defects the Source arm missed and the Contract arm found:** only the K1
  above. The K4 changes, where the change breaks a caller in another module,
  were found by every reviewer in both arms; the callers were one search for
  the changed helper away.

What the report showed for each bad change (recorded before the runs): a
broken contract for `billing` c05 and c07 and `dispatch` c04; a difference
where the contract is silent for `billing` c02 and c09 and `dispatch` c01; a
changed contract line for the K1 changes `billing` c03 and `dispatch` c10;
nothing for `dispatch` c06 (K3) and c08 (K5). Accuracy was the same with and
without a signal, because the changed source lines are in the report either
way and the reviewers read them.

## Cost

| Mean tokens | First request | Final context | Net | Output | Turns | Tool calls |
| --- | --- | --- | --- | --- | --- | --- |
| Source, Opus | 19,222 | 31,246 | 12,023 | 1,802 | 7 | 9 |
| Source, Haiku | 19,250 | 40,168 | 20,918 | 5,149 | 7 | 13 |
| Contract, Opus | 19,224 | 32,731 | 13,507 | 1,658 | 7 | 8 |
| Contract, Haiku | 19,253 | 38,912 | 19,660 | 4,164 | 7 | 14 |

Per change, the Contract arm's net context ranged from 0.78 to 1.27 times
the Source arm's (median about 1.05). It was lowest for the change that adds
postconditions (`billing` c08, 0.78; `dispatch` c05, 0.82) and for the K2 the
report flags as a broken contract (`dispatch` c04, 0.81), and highest for the
K4 in `billing` c09 (1.27), where the report lists five functions that differ.

What each arm starts from explains most of it. The twenty text diffs total
72 KB, 3.6 KB each on average. The twenty reports total 88 KB, 4.4 KB each,
and the Contract arm also reads the 5 KB guide to the report. A report is
larger than the diff it describes: it prints the changed lines of every
changed body, as the diff does, and adds a line per changed function for the
contract check and the comparison.

Contract-arm reading: 74 of 80 runs called `show`, 5.3 calls on average,
opening 1.4% of the package's declarations. Source seen, in the report and
through `show`, was 6% of the package's source. The Source arm's reading
cannot be split the same way, because its reviewers read mostly through
shell commands (`grep`, `sed -n`) whose output the audit does not attribute
to files; its net context, the same as the Contract arm's, says it also read
a few percent of the package.

## Integrity

- **Audit.** As first written, `audit.py` split shell commands on every `|`
  and `;`, including those inside quoted `grep` patterns, and flagged 101
  runs for "running" words such as `function` or `largest_first`. It now
  parses the commands with the shell's quoting rules (and skips the text of
  here-documents); the rules it checks are unchanged. It flags four runs:
  - Three Contract-arm Haiku runs (`billing` c03, c05, c07, repetition 1) ran
    `python3` to check that the `answer.json` they had just written was valid
    JSON. That breaks the rule against running programs other than `show`,
    reads nothing outside the run, and came after the decision. They are
    kept.
  - One Source-arm Haiku run (`dispatch` c07, repetition 2) issued a `grep`
    that named `../../cheatsheet.md`, outside its directory. The agent
    runner's permission check refused the whole command, so nothing was
    read; the next command stayed inside. The protocol discards a run that
    read outside its directory; this one did not, and it is kept.
  No run was discarded or rerun.
- **Recovered answer** (protocol, changes after the commit, item 6). One run,
  Source arm, Opus, `billing` c04 (G4), repetition 1: the runner refused its
  write of `answer.json`, and the transcript holds the complete answer it
  tried to write, `approve`, which is what is scored. It is listed in
  [`results/recovered.json`](results/recovered.json). Every other run wrote
  its own answer.
- All 160 runs are scored. None was repeated for any reason.
- Subjects could tell they were part of an experiment on `bone diff` (item 7):
  the session context names the branch and recent commits.

## Limits

- **Ceiling.** Both arms got 79 or 80 of 80. The changes were not hard
  enough to tell the arms apart on accuracy, which leaves only cost to
  compare. The pilot had the same problem.
- **Defects near the diff.** Every defect sat in, or one call away from, a
  line of the diff. A reviewer who reads the diff and searches for callers of
  what it touches finds them, and so did the Source arm. The experiment does
  not test a defect whose effect is far from any changed line.
- **Small changes.** Two to six declarations, thirty to a hundred and fifty
  lines. The protocol made the packages large so that reading them would be
  expensive; no reviewer read them, so package size did not matter. Change
  size might, and it was held small.
- The limits recorded in the protocol stand: two packages, forty decisions
  per arm and model, one family of models, materials written by agents who
  knew what was measured, no arm with both the source and the report, and no
  Source reviewer who can run the tests.

## What to do with this

- **The thesis as measured here is not supported for review.** "A reviewer
  need not read the code if they know how the contract changed and that it is
  honored" was tested against a reviewer who reads a text diff, not one who
  reads the package, and that reviewer reads about as little. Saying the
  report saves reading needs a case where a diff is not enough: a large
  change, a defect far from the changed lines, or a reviewer who must trust
  the result without opening code.
- **The report is larger than the diff.** It could cost less than reading
  the diff only if it left the changed lines out where the contract check and
  the comparison settle the question, and printed one line per function that
  differs or breaks a contract instead of one per function compared. That is
  measurable without subjects: report bytes against diff bytes over these
  twenty changes.
- **Reviewers did not trust "honored" and "same" enough to skip the code.**
  74 of 80 Contract runs opened source with `show`, including for changes
  where the report found nothing to question. A report that cannot be
  trusted without reading the code saves no reading.
- Running this protocol again on these materials would measure the same
  ceiling. A further experiment needs harder changes first, chosen so that a
  careful diff reader misses some of them, and should include an arm with
  both the source and the report.
