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

## After the experiment: report size (C3)

The second point above was acted on after the experiment, and measured
without subjects. [`experiments/report_size.py`](../report_size.py) computes,
for every recorded change of this experiment and of the
[pilot](../contract-view-pilot/RESULTS.md), the bytes of the text diff the
Source arm got (`diff -ruN`, timestamps dropped) and the bytes of `bone diff`
with its default options. "Before" is the report of the compiler at `150335c`,
before this change; reviewers here got the report of `ee1f0e9`, which is
much the same. "After" is the report as changed. The packages were written for an older compiler, so the script first
inserts the `inout` a call to an inout parameter now needs, in both versions;
the diff is of the files as recorded.

What the report no longer prints:

- the entry of a changed function whose body behaved the same as the old one
  on every input tried, that broke no contract (not even as before the
  change), and whose contract, signature and effects did not change: it is
  named on one summary line instead. With documentation also changed, the
  entry stays and shows the changed documentation lines alone;
- a line for a function that states no `ensures` and did not stop: there was
  nothing to check;
- the input of a broken contract when the difference shown below it is the
  same failure, and when the old version broke it the same way (a hole the
  package had, not the change's);
- lines that restate the header or each other: `implementation: changed`,
  `documentation: changed`, `test: changed` and `comments: changed` (the
  header says `(body)`, `(documentation)` or `(comments)`); `name now:` and
  `visibility now:`; `(public)` and `(private)` (only `public` is marked);
  `of these:` (folded into the `behavior:` line); `not compared` when it is
  the reason the function was `not run`; `source:`;
- the summary lines for facets that did not change and the counts the entries
  already show (implementation, documentation, tests), and counts of zero;
- padding: labels are no longer aligned in a column of 20, and source lines
  carry the mark alone, as in a unified diff;
- of two long outcomes, `was:` and `now:` show the part where they differ.

No broken contract, difference or contract change is dropped: on all 38
changes the "after" report has as many `contract broken`, `differs` and
clause lines as the "before" report.

| Change | Diff | Report before | Before / diff | Report after | After / diff |
| --- | ---: | ---: | ---: | ---: | ---: |
| billing c01 | 3454 | 2893 | 0.84 | 1669 | 0.48 |
| billing c02 | 3144 | 5786 | 1.84 | 3216 | 1.02 |
| billing c03 | 2527 | 3342 | 1.32 | 2449 | 0.97 |
| billing c04 | 3461 | 4954 | 1.43 | 2683 | 0.78 |
| billing c05 | 2636 | 2959 | 1.12 | 1762 | 0.67 |
| billing c06 | 3439 | 2937 | 0.85 | 845 | 0.25 |
| billing c07 | 3908 | 4473 | 1.14 | 2964 | 0.76 |
| billing c08 | 3436 | 3971 | 1.16 | 3282 | 0.96 |
| billing c09 | 4711 | 8590 | 1.82 | 5154 | 1.09 |
| billing c10 | 3493 | 3633 | 1.04 | 2461 | 0.70 |
| dispatch c01 | 4031 | 7128 | 1.77 | 5763 | 1.43 |
| dispatch c02 | 4272 | 5845 | 1.37 | 3850 | 0.90 |
| dispatch c03 | 4660 | 3133 | 0.67 | 1606 | 0.34 |
| dispatch c04 | 2515 | 3344 | 1.33 | 2069 | 0.82 |
| dispatch c05 | 3194 | 5368 | 1.68 | 4483 | 1.40 |
| dispatch c06 | 2444 | 3735 | 1.53 | 1848 | 0.76 |
| dispatch c07 | 6123 | 3326 | 0.54 | 1420 | 0.23 |
| dispatch c08 | 3921 | 2986 | 0.76 | 1646 | 0.42 |
| dispatch c09 | 3131 | 5319 | 1.70 | 3436 | 1.10 |
| dispatch c10 | 3709 | 3432 | 0.93 | 2024 | 0.55 |
| room_booking r1 | 1098 | 2336 | 2.13 | 1628 | 1.48 |
| room_booking r2 | 1295 | 2365 | 1.83 | 1515 | 1.17 |
| room_booking r3 | 498 | 1352 | 2.71 | 660 | 1.33 |
| room_booking r4 | 481 | 2019 | 4.20 | 1203 | 2.50 |
| room_booking r5 | 1670 | 1747 | 1.05 | 1234 | 0.74 |
| room_booking r6 | 545 | 2673 | 4.90 | 1542 | 2.83 |
| stock_allocation r1 | 701 | 3113 | 4.44 | 2085 | 2.97 |
| stock_allocation r2 | 478 | 1048 | 2.19 | 681 | 1.42 |
| stock_allocation r3 | 523 | 2484 | 4.75 | 1379 | 2.64 |
| stock_allocation r4 | 2343 | 3953 | 1.69 | 2628 | 1.12 |
| stock_allocation r5 | 885 | 1059 | 1.20 | 690 | 0.78 |
| stock_allocation r6 | 1184 | 832 | 0.70 | 181 | 0.15 |
| timesheet r1 | 1858 | 3110 | 1.67 | 2144 | 1.15 |
| timesheet r2 | 546 | 2708 | 4.96 | 1639 | 3.00 |
| timesheet r3 | 762 | 1836 | 2.41 | 1066 | 1.40 |
| timesheet r4 | 1104 | 1127 | 1.02 | 369 | 0.33 |
| timesheet r5 | 254 | 2617 | 10.30 | 1613 | 6.35 |
| timesheet r6 | 652 | 950 | 1.46 | 583 | 0.89 |
| **total** | 89086 | 124483 | 1.40 | 77470 | 0.87 |
| **median ratio** (38 changes) | | 7 smaller | 1.49 | 20 smaller | 0.96 |

| Set | Changes | Smaller than the diff, before → after | Median report / diff, before → after | Total report / diff, before → after |
| --- | ---: | --- | --- | --- |
| This experiment (packages of about 3,500 lines) | 20 | 6 → 15 | 1.24 → 0.77 | 1.21 → 0.76 |
| Pilot (packages of 300 to 700 lines) | 18 | 1 → 5 | 2.16 → 1.36 | 2.21 → 1.35 |
| All | 38 | 7 → 20 | 1.49 → 0.96 | 1.40 → 0.87 |

The report is now smaller than the diff for the median change, narrowly, and
for three changes in four of this experiment. Where it is still larger the
reason is the evidence the diff does not have: an input with what each
version did with it. The pilot's changes are one-hunk edits of 250 to 700
bytes, where one example input with its two outcomes is as large as the
diff; `timesheet` r5 adds one `requires` line (254 bytes of diff) and the
report shows the two callers it now stops, each with an input. On this
experiment's changes the larger reports are those with functions that differ
on purpose or downstream (`dispatch` c01 and c05, `billing` c09), each with
an example.
