# Contract-view pilot: results

Run on 2026-12-13 against the protocol in [PROTOCOL.md](PROTOCOL.md), with the
materials frozen at commit `af1f8fb`. All 54 runs completed; none was
discarded, rerun or flagged by the scorer. The protocol was not changed.

## Result

By the rule fixed in advance, the result is **inconclusive**.

| Criterion | Needed to support the thesis | Measured |
| --- | --- | --- |
| Comprehension accuracy, Contract minus Source | within 5 points | 0 (30/30 against 30/30) |
| Review accuracy, Contract minus Source | within 5 points | 0 (18/18 against 18/18) |
| Maintenance successes, Source minus Contract | at most 1 | 0 (6/6 against 6/6) |
| Tokens, Contract as a share of Source | at most 60% | 107% |

Stated plainly:

- **The pilot could not measure a difference in accuracy.** Every run in both
  arms was fully correct. That is a ceiling, not evidence that the contract
  view is as good as the source: tasks this small were easy for the subject
  model either way.
- **The claimed saving in context did not appear.** The Contract arm used 7%
  more tokens than the Source arm, not 40% fewer. Net of the runner's fixed
  overhead it used 22% more, and it was the cheaper arm in 4 of 27 pairs.
- **No Contract-arm run worked from the contract view alone.** All 27 opened
  at least one implementation. They did it selectively, about 9% of a
  package's declarations per run, which is the one part of the thesis the
  pilot gives some support to.

## Accuracy

| | Source | Contract |
| --- | --- | --- |
| Comprehension, all questions | 30/30 | 30/30 |
| answerable from the contract view | 15/15 | 15/15 |
| implementation-dependent | 15/15 | 15/15 |
| about deliberately weak contracts | 4/4 | 4/4 |
| Review, all changes | 18/18 | 18/18 |
| good changes (false rejections) | 9/9 (0) | 9/9 (0) |
| bad: defect shows in the contract delta | 3/3 | 3/3 |
| bad: caught by a contract check in the visible tests | 3/3 | 3/3 |
| bad: regression invisible to contracts and visible tests | 3/3 | 3/3 |
| changes touching weak contracts | 5/5 | 5/5 |
| Maintenance (checks, visible and hidden tests pass) | 6/6 | 6/6 |

No split shows anything, because nothing was got wrong. The Contract arm
caught all three invisible regressions, and did so by opening the old and new
bodies and comparing them, the same way the Source arm did from the text diff.

## Cost

Tokens are the context size of each run at its end, as reported by the agent
runner and read from the run's transcript by script
(`harness/audit_transcripts.py`; per-run values in `results/tokens.json`, with
first-request size, output tokens and turns in `results/token_detail.json`).
Every run starts with 20,878 to 20,896 tokens of runner overhead (system
prompt and tool definitions) before it has read anything; "net" subtracts
that.

| Mean tokens per run | Source | Contract | Contract / Source |
| --- | --- | --- | --- |
| All 27 runs | 31,467 | 33,793 | 1.07 |
| Comprehension (3) | 34,585 | 37,828 | 1.09 |
| Review (18) | 29,846 | 31,448 | 1.05 |
| Maintenance (6) | 34,771 | 38,811 | 1.12 |
| All, net of overhead | 10,585 | 12,908 | 1.22 |
| Comprehension, net | 13,705 | 16,945 | 1.24 |
| Review, net | 8,966 | 10,565 | 1.18 |
| Maintenance, net | 13,882 | 17,919 | 1.29 |

Mean output tokens were 3,951 (Source) and 4,160 (Contract); mean turns 10.8
and 10.5.

| Mean bytes per run | Source | Contract |
| --- | --- | --- |
| Given up front (files, or the contract view; plus the diff or the delta) | 16,566 | 11,369 |
| Printed by `show` | – | 3,863 |
| Total | 16,566 | 15,232 (92% of Source) |
| Comprehension, total | 15,945 | 20,182 (127%) |
| Review, total | 16,877 | 14,610 (87%) |
| Maintenance, total | 15,945 | 14,620 (92%) |

Why there was no saving, in order of weight:

1. **The packages are too small for the view to matter.** A whole package is
   15 to 17 KB, about 4,000 to 5,000 tokens, against 21,000 tokens of fixed
   overhead. Even a view of zero size would have made a run about 85% of the
   Source arm's total, so the 60% threshold could not have been met on these
   packages by any view. I set that threshold without doing this sum; it was
   wrong for materials of this size.
2. **The view given was not compact.** `bone contracts --all --targets` came to
   67–71% of the source bytes. The target and fingerprint lines that `show` and
   `bone patch` need are 38% of that view. Without them the view is 42–44% of
   the source, and the public-only view is 35–39%.
3. **Bodies were opened in every run**, which brought the bytes read to 92% of
   the source, and each `show` call costs a tool call on top of its output.
   In comprehension the Contract arm read more bytes than the Source arm,
   since `show` repeats the contract the subject has already seen.

## Implementation views (Contract arm)

| | Comprehension | Review | Maintenance | All |
| --- | --- | --- | --- | --- |
| Runs | 3 | 18 | 6 | 27 |
| `show` calls, mean per run | 10.7 | 3.7 | 5.0 | 4.7 |
| Runs with at least one | 3 | 18 | 6 | 27 (100%) |
| Share of the package's declarations opened, mean | 26% | 6% | 10% | 9% |

`show` calls per review by kind of change: good 2–10 (mean 4.6), defect in the
contract delta 1, 2 and 9, defect caught by a visible contract check 2 each,
invisible regression 2, 2 and 3. Subjects opened bodies even where the delta
already showed the defect, usually one call to confirm.

The maintenance runs made 9 `try-patch` calls (Contract) and 7 `try-work` calls
(Source). All six patches applied at scoring.

## What the Contract-arm subjects reported

From the `notes` field of the answer files in `results/runs/contract/`. These
are the subjects' own statements, not measurements.

- **Reviews: the delta says "behavior: unknown" for every changed body**, so a
  change that touches a body cannot be approved from the delta. Eleven of the
  eighteen review notes ask for the old and new body side by side in the delta,
  or for the old and new versions to be run on generated inputs.
- **Comprehension: the contracts answered the effect, failure and guard
  questions directly** (the first four or five questions in each package), and
  not the ones about ordering, rounding, stability, which check runs first, or
  exact messages. That matches the split built into the materials. Constant
  values (`overtime_threshold()`, `daily_limit()`) are not in the view.
- **Maintenance: `use` lines.** The view does not show a file's imports and a
  patch cannot add one. Four of the six maintenance notes raise it, and three
  runs worked around it
  (tests moved to another module, literals in place of a new function, logic
  written inline). Two wanted a query for every `match` or `recover` on an
  enum before adding a variant.
- **`bone diff` summary.** One reviewer found "contracts: 1 compatible"
  misleading next to a failure line that said callers may break. The patch
  reports in `results/results.json` also show the known fault where the summary
  says "implementation: unchanged" for a declaration whose contract and body
  both changed.
- **Cheat sheet.** It does not say whether `to_int` accepts leading zeros, or
  that several lines in one `ensures` block are combined with "and".

## Integrity

- Materials, ground truth and scorer were committed (`af1f8fb`) before the
  first run. `harness/selftest.py` passed before the runs.
- Each subject was a fresh Claude Opus agent given the prompt in
  [README.md](README.md) with only the path changed.
- Every transcript was checked by script. Each of the 537 file and shell
  calls named its own run directory, none used a relative path out of it
  or the private directory, and no subject started another agent. No run was
  discarded.
- Scores are the output of `harness/score.py` on the answer files:
  `results/results.json`. The answer files, patches, tool logs and the Source
  arm's edited packages are in `results/runs/`.

## Limits

Those listed in the protocol stand: three small packages, one run per cell, one
subject model, materials written by an agent that knew the hypothesis. Added by
the result:

- At ceiling the accuracy comparison has no power. "Equal" here means "both
  perfect on easy tasks".
- The token measure is final context size. It does not count what a run is
  billed across its turns, and it is dominated by overhead at this package
  size.
- The transcript check looks at tool-call inputs. It would not notice a subject
  that learned something from outside its directory without a tool call, which
  the fresh-agent setup rules out but the check does not prove.

## What to do with this

The pilot does not need repeating as it stands; another 54 runs on these
materials would give the same two answers. What it shows should change first:

1. **`bone diff` has to say something about bodies.** Show the old and new body
   of a declaration whose implementation changed, and run the two versions
   against each other on inputs generated from `requires` (already listed under
   C2 and C6). Until then every review needs the implementation.
2. **Take the target lines out of the default view.** Fetch targets and
   fingerprints only for the declarations a patch touches.
3. **Show imports and constant values in the view, and let `bone patch` add a
   `use` line.**
4. **A second experiment needs packages where reading everything is
   expensive** (thousands of lines, not hundreds), tasks hard enough that the
   Source arm makes mistakes, a weaker subject model alongside Opus, several
   runs per cell, and a token measure taken net of overhead with a threshold
   worked out from the materials' sizes before the runs.

## After the pilot: the review changes run through `bone diff`

Not part of the pilot and not a rerun of it: no subject saw this output. The
first item above is done. `bone diff` now runs each changed function of the new
version against its own contract on generated inputs, and runs the old and new
version of every function against each other. This is what it reports for the
eighteen review changes (`bone diff packages/<name>
tasks/<name>/reviews/<id>/after`), next to the verdict fixed before the runs.
A count such as 26/200 means 26 of 200 generated inputs. "As before" means
the old version broke the same contract on the same input, so the break is
not the change's.

| Change | Verdict | Contract of the changed functions | Behavior against the old version | Unchanged functions affected |
| --- | --- | --- | --- | --- |
| stock_allocation r1 | bad: invisible regression | `fill_rate` broken on 81/200, 79 as before | differs on 26/200: 2 break a contract, 24 allowed by it | `render`: broken on 69/200 (68 as before), differs on 24/200 |
| stock_allocation r2 | good | `backorders` honored (stopped on a defect on 5/200) | same | |
| stock_allocation r3 | bad: breaks a postcondition | `take` broken on 179/200 | differs on 179/200, all break a contract | `allocate`: broken on 5/200, in `take` |
| stock_allocation r4 | good: adds an error | `allocate` honored; `validate` and `explain` state no `ensures` | `allocate` differs on 62/200, `validate` on 73/200, all allowed; `explain` same | |
| stock_allocation r5 | bad: contract weakened | `allocate` honored | same | |
| stock_allocation r6 | good | `by_priority` honored | same | |
| room_booking r1 | good | `free_spans` honored (stopped on a defect on 3/106) | differs on 3/106, all allowed | |
| room_booking r2 | bad: new failure and effect | `utilization` and `run_commands` state no `ensures` | same | |
| room_booking r3 | good | `cancel` broken on 6/200, as before | same | |
| room_booking r4 | bad: invisible regression | `parse_clock` honored | differs on 1/200, allowed | `span_at`: differs on 1/200, states no `ensures` |
| room_booking r5 | good: adds a function | `bookings_of`, added, honored | nothing to compare | |
| room_booking r6 | bad: breaks a postcondition | `book` broken on 6/200 | differs on 6/200, all break a contract | |
| timesheet r1 | good: adds a feature | `parse_entries` honored; `day_number`, added, states no `ensures` | differs on 12/200, all allowed | |
| timesheet r2 | bad: breaks a precondition | `payslip` broken on 196/200 (6 as before), the `requires` of `pay_for` | differs on 191/200: 190 break a contract | `payroll`: broken on 47/200 (4 as before) |
| timesheet r3 | bad: invisible regression | `choose_rate` states no `ensures` | differs on 5/200, nothing stated against it | |
| timesheet r4 | good | `payslip` broken on 6/200, as before | same | |
| timesheet r5 | bad: new precondition | `pay_for` honored | differs on 170/200, all refused by the new `requires` | `payslip`: broken on 15/200 (4 as before); `payroll`: on 12/200 (3 as before); both the `requires` of `pay_for` |
| timesheet r6 | good | `workers` honored | same | |

Read against the verdicts:

- A contract newly broken is reported for five of the nine bad changes and
  for none of the nine good ones. Four of the five are the changes that break
  a contract at run time, three in their own body and one, the new
  precondition of `pay_for`, in the two callers it now stops, which is why
  that change is bad. The fifth, `fill_rate`, breaks its postcondition on two
  inputs that were malformed to begin with.
- The three invisible regressions are what the pilot called them: the new
  results are allowed by the contract (`fill_rate`, `parse_clock`) or there
  is no `ensures` to hold them against (`choose_rate`). The report shows each
  with an input and both results, and says the contract is silent. For
  `choose_rate` the input is an own rate that is not a number with a valid
  default, the case the reviewers found by reading both bodies.
- The two bad changes with nothing reported under contract or behavior are
  bad in how the contract changed, not in what the code does: one removes
  postconditions, the other turns a precondition into a failure. The facet
  lines show both.
- Three good changes differ where the contract allows it. Two add something,
  which is their purpose; the report does not know intent, and the reviewer
  still decides whether a difference is the wanted one. The third,
  `room_booking` r1, is a rewrite of `free_spans` that the ground truth calls
  equivalent. It is equivalent only for calendars whose bookings do not
  overlap and lie within opening hours, which no contract states; a subject
  noted the same in the pilot. The three inputs on which it differs are
  calendars that break that rule.
- Two good changes touch a function whose contract was already broken on a
  few generated inputs (`cancel`, `payslip`), and `fill_rate` and `render`
  break theirs on a third or more of the inputs in the old version too. The
  inputs are records put together field by field that no caller of the
  package builds, such as a line with more allocated than requested. No
  `requires` rules them out: the packages rely on invariants of their data
  that they do not state. A refined type over the record could state them.
- The detection of `room_booking` r4 rests on one input of 200 (the text
  `"60"`). Inputs are random, so a difference this narrow can be missed.
- Source is left out by default where the behavior is the same and no
  contract newly broken: for `by_priority` in `stock_allocation` r6, for
  example, the report is 17 lines instead of 52.

The size of the `bone diff` report on these eighteen changes, against the
text diff, before and after the report was made smaller (C3), is in
[the contract-review results](../contract-review/RESULTS.md#after-the-experiment-report-size-c3).
