# Third contract-review experiment: results

240 runs on 2026-12-14: 20 changes, three arms, Claude Opus and Claude Haiku,
two repetitions each. The changes and ground truth were committed before any
run (`ad13519`), and the run directories were built by `prepare.py` with the
Release build of that commit. Each run was a fresh general-purpose agent, run
through Claude Code's Workflow tool at most 14 at a time, whose whole prompt
was the protocol's single sentence. Scoring was done by `score.py`
(`score.txt`, `results.json`); context was measured by `audit.py`
(`tokens.json`, `audit.txt`).

## Decisions

| Arm | Correct | Bad approved | Good rejected | Net context (tokens) |
| --- | --- | --- | --- | --- |
| Source | 78/80 (97.5%) | 0/40 | 2/40 | 23,562 |
| Contract | 67/80 (83.8%) | 5/40 | 7/40 | 24,964 |
| Both | 70/80 (87.5%) | 2/40 | 7/40 | 25,255 |

By model, correct: Source 38/40 Opus and 40/40 Haiku; Contract 37/40 Opus
and 30/40 Haiku; Both 34/40 Opus and 36/40 Haiku.

## The decision rule, as fixed in advance

- **Ceiling.** Source decided 97.5% correctly, pooled. As in the two earlier
  experiments, the changes were not hard enough for a reader of the diff, and
  the protocol says the accuracy readings are at the ceiling. They are given
  below because they are still informative about where the report fails.
- **Contract against Source:** inconclusive pooled (13.7 points less
  accurate, 12.5 points more bad changes approved, net context ratio 1.06).
  For Haiku alone it counts against the thesis (25 points less accurate);
  for Opus alone it is inconclusive (2.5 points).
- **Both against Source:** the report misleads (10 points less accurate,
  12.5 points more good changes rejected), at a net context ratio of 1.07.
- **Context.** Unlike the second experiment, the Contract arm read no less
  than the Source arm (ratio 1.06). The packages' contract views are 41.5% of
  their source, and subjects opened `show` 9 times per run on average.

## Where the arms failed

All 22 wrong decisions of the Contract and Both arms are on six changes:

| Change | Kind | Wrong (Contract, Both) | What the report showed |
| --- | --- | --- | --- |
| billing c05 | G3 good | 4, 3 | `contract broken` on 2 of 217 inputs: `execute` with a negative tier minimum or cap stops on a refined type |
| dispatch c02 | G2 good | 2, 3 | `contract broken`: `explain_pricing` with a credit above 10^12 stops on `format_money`'s precondition |
| billing c02 | K2 bad | 3, 2 | Differences allowed by the contract; no generated input reached the defect: `Cents(unit x qty)` in `extended_price` exceeds the `Cents` bound of 10^11 (e.g. 20,000 x 100,000.00); the product itself fits in `Int64` |
| dispatch c01 | K3 bad | 2, 0 | Differences and contract lines; the defect in the untouched `can_carry` was not visible |
| billing c09 | G2 good | 1, 1 | Subjects rejected a new public helper with its own `ensures` as API the intent did not name (Source: 2) |
| dispatch c10 | G4 good | 1, 1 | `step limit exceeded` on routing inputs that finished before; read as a regression |

The Source arm's two errors are both billing c09, the same reason as above.

- **The report's strongest signal misleads on good changes.** On both good
  changes for which it printed `contract broken`, the broken inputs are real:
  a public function stops on a refined type or a precondition for an input
  its signature admits. The ground truth, fixed before the runs, calls these
  changes good because no caller in the package produces such an input.
  Readers of the source agreed with the ground truth every time; readers of
  the report rejected 12 of 16 times. A broken contract on an input no caller
  can produce is reported exactly like one a caller can.
- **The report missed the one far-away defect that needs large values: a refined-type bound exceeded, not an `Int64` overflow**
  (billing c02, K2): its generated inputs stay small, so it showed only
  allowed differences, and five of eight subjects with the report approved.
  The Source arm found it eight times out of eight by reading `extended_price`.
- **K1, K4 and K5 were decided correctly by every arm in every run.** The K5
  changes, the kind the report cannot see, did not mislead anyone with the
  report.
- **In the Both arm** every subject read both the report and the source; its
  two approvals of a bad change and its eight wrong decisions on good changes
  (seven rejections and one answer without a decision) were all made with the
  report read.

## Integrity

- No transcript reads anything from the ground truth, the hidden tests, the
  change tests, `_private/` or the repository. `audit.py` flags 10 runs for
  commands it cannot classify: `show` output saved to scratch files in
  `/tmp` and diffed (four runs), `cd` into the run directory followed by
  relative paths (three), `python3` checking the subject's own `answer.json`
  (two) and a process substitution over `show` output (one). All were
  checked by hand and stay inside the run directory; none was rerun.
- Two Haiku runs (`contract/haiku/2/billing/c09`,
  `both/haiku/1/dispatch/c02`) left a stray closing brace after their answer,
  so `answer.json` is not valid JSON and they are scored as having no
  decision, that is wrong. Read by hand, the first approves (which would be
  correct) and the second rejects (wrong either way). Counting the first would
  make Contract 68/80 and Contract Haiku 31/40; no reading of the decision
  rule changes.
- Nothing was rerun.

## What this says for the tool

1. A `contract broken` finding should say whether any caller in the package
   can produce the input, or the report should separate "broken on inputs the
   signature admits" from "broken on inputs the package produces". As it
   stands, the most alarming line of the report was wrong more often than
   right on good changes.
2. Generated inputs should include values near the declared bounds of the
   refined types they flow into (as C2's boundary inputs do for parameters),
   so that a bound exceeded only with large values shows up.
3. As in both earlier experiments, the changes did not beat a careful reader
   of the diff. A fourth attempt at "hard" changes is not recommended; the
   tool-design findings above are the useful output.
