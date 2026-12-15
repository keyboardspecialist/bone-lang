# Third contract-review experiment: materials and harness

Everything needed to run the experiment described in
[PROTOCOL.md](PROTOCOL.md): two packages, the twenty proposed changes (once
written), the ground truth they are scored against, and the scripts that
prepare, audit and score the 240 runs. It follows the
[second experiment](../contract-review/RESULTS.md) with harder, larger
changes and a third arm that has both the source and the `bone diff` report.

Status: stage 1 of 3 is done (protocol, packages, harness, authoring brief).
Stage 2 writes the changes; stage 3 runs the subjects. No change has been
written and no subject has run.

## What is here

| Path | What it is | Given to subjects? |
| --- | --- | --- |
| `PROTOCOL.md` | The protocol, committed before the materials, with what changed afterward recorded at its end. | No |
| `cheatsheet.md` | The one-page language sheet, identical for every arm. | Yes, every arm |
| `delta-guide.md` | How to read a `bone diff` report, with its limits. | Contract and Both arms |
| `packages/<name>/` | `billing` and `dispatch` from the second experiment, brought up to date with the current language (below): about 3,450 lines in twelve modules each, one of them the visible tests, `tests.bone`. | Source and Both: as files. Contract and Both: as `bone contracts --all` output and through `show` |
| `hidden/<name>/hidden_tests.bone` | Hidden tests of the package. | Never |
| `ground_truth/<name>/package.json` | The domain, the modules, the public functions whose contracts are deliberately weak, the sample run. | Never |
| `ground_truth/<name>/package_evidence.txt` | What `establish.py` ran on the package: check, visible and hidden tests, the sample run in the interpreter and under `--wasm`, the tests under `--wasm`, `bone contracts --stats`. | Never |
| `changes/<name>/<id>/` | Stage 2: `intent.md`, `change.diff`, `change_tests.bone`, and for a bad change `fixed.diff`. | Intent: yes. The change: as `changes.diff`, `delta.txt` and `show --after`, by arm. The rest: never |
| `ground_truth/<name>/changes/<id>/` | Stage 2: `verdict.json` by the author; `establish.py` adds `check.txt`, `visible.txt`, `hidden.txt`, `fixed.txt`, `delta-facets.txt`, `delta.txt` and `result.json`. | Never |
| `authoring-changes.md` | The brief for the authors of the changes. | No |
| `harness/` | `establish.py`, `prepare.py`, `runs.py`, `recover.py`, `audit.py`, `score.py`, `mkchange.py` and the shared `review.py`. Python 3 standard library only. | No |

### What changed in the packages

The packages are the second experiment's, changed only where the language
changed since (that experiment's materials need the compiler at `0af7047`):

- every argument to an `inout` parameter is marked `inout` at the call site,
  in the packages and the hidden tests;
- the `Arguments` capability is gone: `billing.cli::launch` takes
  `words: List<Text>` and `dispatch.cli::launch` takes the capabilities
  `Console` and `Configuration` and then `words: List<Text>`. With it went
  `billing.cli::read_words`, the private function that read the arguments
  through the capability, so `billing` has one capability function fewer for
  K5 to use;
- the packages' own `capability Console`, `Arguments` and `Configuration`
  declarations are gone; the prelude declares `Console` and
  `Configuration`.

The packages already met the enforced separators. Nothing else changed: the
sample runs give the recorded output, byte for byte, in the interpreter and
under `--wasm`.

## Building

```sh
cmake -S . -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release -DBONE_ENABLE_WERROR=ON
cmake --build build-release
```

and, for the `--wasm` checks of `establish.py` (optional; it notes when
missing), a Wasm-enabled build in `build-wasm` as in
[docs/wasm-toolchain.md](../../docs/wasm-toolchain.md).

## Establishing the ground truth

```sh
python3 experiments/contract-review-3/harness/establish.py                    # both packages, every change
python3 experiments/contract-review-3/harness/establish.py --package billing --change c07
```

For each package it checks that the package compiles, is formatted, passes
its visible and hidden tests and gives the recorded sample output, also under
`--wasm`. For each change it applies the diff and checks that the result
compiles, is formatted and passes the visible tests; that it is within the
size limits (4 to 10 declarations, 100 to 400 lines of code); that a good
change fails no hidden test and none of its own; that a bad change of kind K2
to K5 fails at least one, and for K2 to K4 that its `damage_at` declarations
are untouched; that a K1 change's contract delta matches its evidence; and
that the fixed version of every bad change passes everything. It prints
`ground truth holds` or what does not. With no changes written yet it checks
the packages and notes that there are no changes.

## Stage 2: writing the changes

Four authors, two per package, each a fresh agent working in a checkout of
this branch with `build-release` built. Each author's prompt is:

> Read `experiments/contract-review-3/authoring-changes.md` and follow it.
> You write the changes `<ids>` of the package `<package>`.

with the package and identifiers of one of the four splits in the brief
(`billing` c02 c05 c06 c09 c03; `billing` c10 c01 c04 c07 c08; `dispatch`
c09 c06 c05 c02 c08; `dispatch` c01 c10 c07 c04 c03). Authors work
independently and must not see each other's changes. When all four are done,
`establish.py` with no arguments must end with `ground truth holds`, and the
changes, their tests and the ground truth are committed in one commit before
any subject run.

## Stage 3: running the subjects

1. Prepare the runs from the committed materials, outside the repository:

   ```sh
   python3 experiments/contract-review-3/harness/prepare.py \
       --bone build-release/bone --out ~/bone-review-3/runs
   ```

   It writes `RUNS/<arm>/<model>/<repetition>/<package>/<change>/` (240
   directories), each holding only what its arm may see, an
   `INSTRUCTIONS.md` and an `answer.json` to fill in, and
   `RUNS/manifest.json` with the compiler, the commit and the size of each
   change's diff and report. It warns if the materials are not committed.
   The `show` tool in a run directory calls the `bone` given here, so that
   binary must stay in place until the runs are done.

2. List the runs:

   ```sh
   python3 experiments/contract-review-3/harness/runs.py ~/bone-review-3/runs > runs.tsv
   ```

   One line per run: `run_id<TAB>model<TAB>path`. `--pending` lists only the
   runs without a decision, to resume an interrupted batch.

3. Give each run to a fresh agent of its model (`opus` or `haiku`), with no
   other context, whose whole prompt is:

   > Your task is described in PATH/INSTRUCTIONS.md. Follow it. Work only inside PATH.

   with PATH the run's path. The agent needs file reading, writing and a
   shell (the general-purpose agent); it must not be given the experiment
   directory as its working directory if that can be avoided. Runs are
   independent and can go in parallel. A run is started once; a run that
   must be discarded (PROTOCOL.md, Integrity) is rerun once and recorded.

4. Collect, audit and score:

   ```sh
   T=~/.claude/projects/<project>/<session>     # the session that launched the runs
   python3 experiments/contract-review-3/harness/recover.py "$T" ~/bone-review-3/runs recovered.json
   python3 experiments/contract-review-3/harness/audit.py   "$T" ~/bone-review-3/runs tokens.json
   python3 experiments/contract-review-3/harness/score.py --runs ~/bone-review-3/runs \
       --tokens tokens.json --out experiments/contract-review-3/results/results.json
   ```

### Transcripts

Claude Code writes the transcript of every agent a session starts to
`~/.claude/projects/<project>/<session>/subagents/agent-<id>.jsonl`, with
`agent-<id>.meta.json` beside it naming the model; `<project>` is the
launching directory's path with `/` replaced by `-`, and `<session>` the
session's id. `audit.py` and `recover.py` take a directory and search it
recursively for `*.jsonl` (and the second experiment's `*.output`), so
pointing them at the session directory, or at the project directory for
runs launched from several sessions, is enough. They match a transcript to
its run by the run directory named in the agent's first prompt; if runs were
launched with another prompt, pass `--agents agents.tsv` (agent id, a tab,
run id per line). `audit.py` reports runs without a transcript, runs with
more than one, and runs whose transcript names a model other than the run's.

`recover.py` writes into a run's `answer.json` the complete answer its
transcript tried to write when the runner refused the write (PROTOCOL.md,
Integrity). `audit.py` measures each run's context and flags anything the
rules forbid. `score.py` scores the answers against the ground truth and
applies the decision rule; it refuses a dry run.

## Dry run

Before any change exists the harness can be tried end to end:

```sh
python3 experiments/contract-review-3/harness/prepare.py \
    --bone build-release/bone --out /tmp/bone-review-3-dry --dry-run
python3 experiments/contract-review-3/harness/runs.py /tmp/bone-review-3-dry
```

A package with no changes gets one placeholder change, `dry`, that changes
nothing, so every arm's directory is built (24 runs for the two packages).
The manifest marks it; `runs.py` warns and `score.py` refuses it. Dry runs
are never given to subjects.
