# Contract-view pilot: materials and harness

This directory holds everything needed to run the pilot described in
[PROTOCOL.md](PROTOCOL.md): the materials subjects see, the ground truth they
are scored against, and the scripts that prepare and score the 54 runs. The
pilot has been run; the outcome is in [RESULTS.md](RESULTS.md) and the data in
`results/`.

The runs used the compiler at commit `af1f8fb`. `bone diff` has changed since:
it now shows the changed lines of changed bodies and compares the behavior of
the two versions on generated inputs. The harness turns both off (`--no-source
--no-behavior`) so that the delta it prepares is the one the subjects saw; one
summary line is worded differently. The recorded `delta.txt` files are
kept as they were at the run. The packages also use the `Arguments` capability
and `--i64` entry points, which the compiler has since replaced with typed
entry parameters, so the materials need the compiler at commit `0af7047` or
earlier.

## What is here

| Path | What it is | Given to subjects? |
| --- | --- | --- |
| `PROTOCOL.md` | The fixed protocol. | No |
| `cheatsheet.md` | The one-page language sheet, identical for both arms. Every snippet compiles (`selftest.py` checks). | Yes, both arms |
| `packages/<name>/` | The three packages: `stock_allocation`, `room_booking`, `timesheet`. Each has three code modules and a visible-test module, `tests.bone`. | Source arm: as files. Contract arm: as `bone contracts --all --targets` output and through `show` |
| `tasks/<name>/comprehension.json` | The ten questions and their options (no answers). | Yes, rendered as `task.md` |
| `tasks/<name>/reviews/<id>/` | Six candidate changes: `intent.md` and the full changed package in `after/`. | Intent: yes. The change: as `changes.diff` (Source) or `delta.txt` and `show --after` (Contract) |
| `tasks/<name>/maintenance/<id>/task.md` | Two maintenance tasks. | Yes |
| `hidden/<name>/hidden_tests.bone` | Hidden tests of the package. | Never |
| `hidden/<name>/maintenance/<id>/maintenance_tests.bone` | Acceptance tests of a maintenance task. | Never |
| `ground_truth/<name>/` | Answers and the evidence that established them (see below). | Never |
| `harness/` | `prepare.py`, `score.py`, `selftest.py`, `establish.py`, `run_hidden.py` and the shared `bonepilot.py`. Python 3 standard library only. | No |

`ground_truth/<name>/` holds:

- `package.json`: domain, modules, the public functions whose contracts are
  deliberately weak (fixed before any run), and a sample command line;
- `package_evidence.txt`: `bone check`, `bone fmt --check`, visible and hidden
  tests, `bone contracts --stats`, a sample `bone run`, and the same run and
  tests under `--wasm`;
- `comprehension.json`: for each question the correct option, whether it is
  answerable from the contract view or implementation-dependent, the probe
  that establishes it, and for the contract-answerable ones the derivation
  from the view with the quoted view text; `probes/<q>/` holds each probe
  program and its recorded output, and `comprehension_evidence.json` records
  which option each probe showed to hold;
- `reviews/<id>/verdict.json`: good or bad, the kind of bad change, and why;
  next to it `check.txt`, `visible.txt`, `hidden.txt`, `delta.txt` and
  `result.json` record what running the changed package gave;
- `maintenance/<id>/`: the reference solution as a full package
  (`solution/`) and as a patch (`solution.patch`), with `evidence.txt` and
  `result.json` showing that the task's hidden tests fail on the unchanged
  package, pass on the solution, and that the patch applies cleanly.

All of it is regenerated and re-checked by

```
python3 harness/establish.py --bone ../../build/bone [--wasm-bone ../../build-wasm/bone]
```

which exits with status 1 if any recorded answer disagrees with what was run.
`python3 harness/run_hidden.py <package> [--dir DIR] [--maintenance ID]` runs
the visible and hidden tests of a package, or of any changed copy of it, in a
scratch copy.

## Preparing the runs

```
python3 harness/selftest.py --bone ../../build/bone          # must print "selftest passed"
python3 harness/prepare.py --bone ../../build/bone --out RUNS
```

`RUNS/<arm>/<package>/<task>/` is one run (`arm` is `source` or `contract`;
`task` is `comprehension`, `review-r1` … `review-r6`, `maintenance-m1`,
`maintenance-m2`). Each holds only what its arm may see, `INSTRUCTIONS.md`
and an `answer.json` template. The package sources the Contract arm's `show`
and `try-patch` scripts read are in `RUNS/_private/`, outside every run
directory; the instructions tell subjects not to read anything outside their
directory. `RUNS/manifest.json` lists the runs. Prepare a fresh `RUNS` for
the experiment; do not reuse the selftest's.

Give each subject a fresh agent with no memory of other runs, working
directory set to its run directory, and exactly this prompt, with only the
path changed:

> Your working directory is `RUN_DIR`. Read `RUN_DIR/INSTRUCTIONS.md` and do
> exactly what it says. Work only inside `RUN_DIR`: do not read, list or
> search anything outside it. When you have written your answer, stop.

A run whose transcript shows it reading anything outside its directory is
discarded and rerun once (PROTOCOL.md, Integrity); record discards by hand.

## Scoring

```
python3 harness/score.py --runs RUNS --out results.json [--tokens tokens.json]
```

`tokens.json` maps run ids (`contract/room_booking/review-r3`) to the token
counts reported by the agent runner; without it every run's `tokens` field
stays `null` and the cost table reports bytes only. `results.json` holds one
record per run (answers and per-question correctness, review decision, false
approval or rejection, maintenance outcome with check, visible and hidden
test results, `show` and `try-patch` / `try-work` calls, declarations opened
out of the package's total, bytes given, flags for missing or malformed
answers) and the tables of the protocol's Measurements section:
comprehension (overall, contract-answerable versus implementation-dependent,
weak versus other contracts, per package), review (overall, false approvals
and rejections, each kind of bad change), maintenance, cost, implementation
views, and the protocol's decision rule computed from them.

Notes on the harness that matter when reading results:

- Maintenance is scored on a scratch copy with the package's original
  `tests.bone` restored, so a subject cannot pass by editing the visible tests;
  `own_tests_pass` records whether the subject's own copy passed its tests.
- Both arms of a maintenance task can try their change before submitting:
  the Contract arm with `./try-patch`, the Source arm with `./try-work`, each
  running `bone check` and the visible tests. Neither arm can run anything in
  comprehension or review runs except the Contract arm's `show`.
- "Bytes given" counts what differs between the arms: the source files (and
  `changes.diff`) for the Source arm, `contracts.txt` (and `delta.txt`) for
  the Contract arm. The cheat sheet, instructions, task statement and test
  results are the same for both and are counted separately as
  `common_bytes`. Bytes printed by `show` are recorded as `show_bytes`.
