# Contract-review experiment: materials and harness

Everything needed to run the experiment described in
[PROTOCOL.md](PROTOCOL.md): two packages, twenty proposed changes, the ground
truth they are scored against, and the scripts that prepare, audit and score
the 160 runs. The result is in [RESULTS.md](RESULTS.md), and every answer in
[`results/`](results/).

The packages use the `Arguments` capability and `--i64` entry points, which
the compiler has since replaced with typed entry parameters; build and run the
materials with the compiler at commit `0af7047`.

## What is here

| Path | What it is | Given to subjects? |
| --- | --- | --- |
| `PROTOCOL.md` | The protocol, committed before the materials were written, with what changed afterward recorded at its end. | No |
| `cheatsheet.md` | The one-page language sheet, identical for both arms. | Yes, both arms |
| `delta-guide.md` | How to read a `bone diff` report, with its limits. | Contract arm |
| `packages/<name>/` | The packages, `billing` and `dispatch`: about 3,500 lines in twelve modules each, one of them the visible tests, `tests.bone`. | Source arm: as files. Contract arm: as `bone contracts --all` output and through `show` |
| `changes/<name>/<id>/` | Ten changes per package: `intent.md` (what the author says the change is for), `change.diff`, `change_tests.bone` (tests the author of the change wrote to pin what it must do), and for a bad change `fixed.diff`, the same change without its defect. | Intent: yes. The change: as `changes.diff` (Source) or `delta.txt` and `show --after` (Contract). The rest: never |
| `hidden/<name>/hidden_tests.bone` | Hidden tests of the package. | Never |
| `ground_truth/<name>/` | What is true about the package and each change, with the evidence (see below). | Never |
| `authoring-changes.md` | The brief the authors of the changes worked from. | No |
| `harness/` | `establish.py`, `prepare.py`, `recover.py`, `audit.py`, `score.py`, `mkchange.py` and the shared `review.py`. Python 3 standard library only. | No |
| `results/` | `results.json` (every run scored, and the tables), `tokens.json`, `audit.txt`, `recovered.json`, and `runs/<run>/` with each run's `answer.json` and, in the Contract arm, its `tool-calls.log`. | No |

`ground_truth/<name>/` holds:

- `package.json`: the domain, the modules, the public functions whose
  contracts are deliberately weak, fixed before any change was written;
- `package_evidence.txt`: `bone check`, `bone fmt --check`, the visible and
  hidden tests, `bone contracts --stats`, a sample run, and the same under
  `--wasm`;
- `changes/<id>/verdict.json`: the kind (K1 to K5 bad, G1 to G5 good), the
  verdict, why, the declarations at fault, and for K1 the lines of the
  contract delta that contradict the intent. Next to it `establish.py` writes
  `check.txt`, `visible.txt`, `hidden.txt`, `fixed.txt`, `delta-facets.txt`,
  `delta.txt` (the full `bone diff` report subjects of the Contract arm get)
  and `result.json`.

## Establishing the ground truth

```sh
python3 harness/establish.py                       # both packages, every change
python3 harness/establish.py --package billing --change c07
```

For each package it checks that the package compiles, is formatted, and
passes its visible and hidden tests. For each change it applies the diff and
checks that the result compiles, is formatted and passes the visible tests;
that a good change fails no hidden test and none of its own tests; that a bad
change of kind K2 to K5 fails at least one; that a K1 change fails none and
its contract delta matches the recorded evidence; and that the fixed version
of every bad change passes everything. It prints `ground truth holds` or
what does not.

## Running the experiment

```sh
python3 harness/prepare.py --bone ../../build/bone --out RUNS
```

writes one directory per run, `RUNS/<arm>/<model>/<repetition>/<package>/<change>/`,
holding only what that arm may see, an `INSTRUCTIONS.md` and an `answer.json`
to fill in. Each run is given to a fresh agent whose whole prompt is the path
of its directory and the request to follow `INSTRUCTIONS.md`.

```sh
python3 harness/recover.py TRANSCRIPTS RUNS agents.tsv recovered.json
python3 harness/audit.py TRANSCRIPTS RUNS agents.tsv tokens.json
python3 harness/score.py --runs RUNS --tokens tokens.json --out results/results.json
```

`recover.py` takes, for a run whose `answer.json` holds no decision, the
complete answer its transcript shows it tried to write (protocol, changes
after the commit, item 6). `audit.py` reads each agent's transcript: the tokens of its context at the
first and at the last request, its tool calls, the files it read, and anything
it did that the rules forbid (reading outside its directory, running a
program other than `show`, starting another agent). `score.py` scores the
answers against the ground truth and applies the decision rule of the
protocol.
