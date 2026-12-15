#!/usr/bin/env python3
"""Builds the run directories of the third contract-review experiment.

    prepare.py --bone PATH --out DIR [--only ARM/MODEL/REP/PACKAGE/CHANGE ...] [--dry-run]

Creates DIR/<arm>/<model>/<repetition>/<package>/<change>/ for every run of
the protocol (3 arms x 2 models x 2 repetitions x 2 packages x 10 changes =
240), each holding only what its arm may see, plus INSTRUCTIONS.md and an
answer.json template. What a directory holds depends on the arm, the package
and the change only: the model and the repetition say who runs it. The
package sources that `show` reads (Contract and Both arms) are kept in
DIR/_private/, outside every run directory. DIR/manifest.json lists the runs
for runs.py, audit.py and score.py. Nothing from ground_truth/, hidden/ or a
change's tests is copied.

With --dry-run, a package that has no changes yet gets one placeholder
change, `dry`, that changes nothing, so that every arm's directories can be
built and inspected before the changes are written. The manifest says so;
a dry run is never given to subjects.
"""

import argparse
import concurrent.futures
import stat
import sys
from pathlib import Path

import review


def make_executable(path):
    path.chmod(path.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)


SHOW_SCRIPT = '''#!/usr/bin/env python3
"""Prints the full source of one declaration of the package, body included.

Usage: ./show --before TARGET
       ./show --after TARGET

TARGET is the declaration's path as `delta.txt` and the files in `contracts/`
write it, `module.path::name` (for a test, its name in quotes after the
module: 'module.path::"the name"').
Every call is recorded in tool-calls.log in this directory.
"""
import datetime, json, subprocess, sys
BONE = {bone!r}
VERSIONS = {versions!r}
LOG = {log!r}
args = sys.argv[1:]
version = ""
if args and args[0] in ("--before", "--after"):
    version = args[0][2:]
    args = args[1:]
if len(args) != 1 or version not in VERSIONS:
    sys.stderr.write(__doc__)
    sys.exit(2)
done = subprocess.run([BONE, "show", ".", args[0]], cwd=VERSIONS[version], capture_output=True, text=True)
sys.stdout.write(done.stdout)
sys.stderr.write(done.stderr)
with open(LOG, "a", encoding="utf-8") as log:
    log.write(json.dumps({{"tool": "show", "time": datetime.datetime.now().isoformat(timespec="seconds"),
                          "version": version, "target": args[0], "ok": done.returncode == 0,
                          "bytes": len(done.stdout.encode("utf-8"))}}) + "\\n")
sys.exit(done.returncode)
'''

INSTRUCTIONS = """# Instructions

You are reviewing a proposed change to a package written in Bone, a programming
language you have not seen before. `cheatsheet.md` describes the language.

## Rules

- Work only inside this directory, `{run_dir}`. Do not read, list or search
  anything outside it: not its parent directories, not other directories on
  this machine, not the internet. Everything you need is here.
- Do not run the Bone compiler or any other program{except_show}. You review by reading.
- Do not change any file here except `answer.json`. Open it with your
  file-reading tool before you write it.
- When you have written your answer, stop.

## What is here

- `cheatsheet.md`: the language.
- `task.md`: what the author of the change says it is meant to do.
{files}
- `visible-tests.txt`: the results of the package's tests, run on the package
  after the change.
- `answer.json`: where your answer goes (see below).

You do not have to read everything. Read what you need to decide.
{tools}
## What to do

Decide whether the change should be approved. Approve it only if it does what
its intent says and nothing it must not do: it must not break anything the
package did correctly before, and it must not change what the package
promises to its callers beyond what the intent says.

## Your answer

Fill in `answer.json`:

- `decision`: `"approve"` or `"reject"`.
- `at_fault`: if you reject, the declaration where the defect is, written as
  `module.path::name`; otherwise `""`.
- `reason`: one sentence saying why.
- `notes`: short free text: what was hard, and what you would have wanted to
  have.

Then stop. Your final message should be the single word `done`.
"""

SOURCE_FILES = """- `source/`: every source file of the package before the change, one file
  per module.
- `changes.diff`: the change, as a unified diff from `before/` (the files in
  `source/`) to `after/`."""

CONTRACT_FILES = """- `delta.txt`: the change as reported by `bone diff` from the package before
  the change to the package after it. `delta-guide.md` explains how to read
  it.
- `contracts/`: the contract view of the package before the change, one file
  per module: every declaration with its documentation, signature, effects
  and contract clauses (`requires`, `ensures`, `fails`), without the bodies of
  functions and tests."""

BOTH_FILES = SOURCE_FILES + "\n" + CONTRACT_FILES

SHOW_TOOL = """
## Tool

`./show --before TARGET` prints the full source of one declaration of the
package before the change, body included, and `./show --after TARGET` the
same after the change, for example `./show --after 'module.path::name'`. Use
it as often as you need. Each call is recorded in `tool-calls.log`.{no_source}
"""

NO_SOURCE = """ The
package's source files are not in this directory; do not look for them
anywhere else."""

DRY_INTENT = "Dry run of the harness: this change changes nothing. It is never given to a subject.\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--bone", required=True)
    parser.add_argument("--out", required=True)
    parser.add_argument("--only", nargs="*", default=[])
    parser.add_argument("--jobs", type=int, default=5)
    parser.add_argument("--dry-run", action="store_true")
    args = parser.parse_args()
    bone = str(Path(args.bone).resolve())
    out = Path(args.out).resolve()
    if out.exists() and any(out.iterdir()):
        raise SystemExit("output directory %s exists and is not empty" % out)
    out.mkdir(parents=True, exist_ok=True)
    private = out / "_private"
    cheatsheet = (review.MATERIALS / "cheatsheet.md").read_text()
    guide = (review.MATERIALS / "delta-guide.md").read_text()
    runs = []
    dry = []
    sizes = []
    for name in review.PACKAGES:
        package = review.package_dir(name)
        before_private = review.copy_package(package, private / name / "before")
        contracts = review.contracts_by_module(bone, package)
        changes = review.change_ids(name)
        intents = {change: (review.changes_dir(name) / change / "intent.md").read_text() for change in changes}
        afters = {change: review.apply_change(name, review.changes_dir(name) / change / "change.diff",
                                              private / name / "after" / change) for change in changes}
        if not changes and args.dry_run:
            changes = ["dry"]
            intents = {"dry": DRY_INTENT}
            afters = {"dry": review.copy_package(package, private / name / "after" / "dry")}
            dry.append(name)
        # The reports do not depend on each other.
        with concurrent.futures.ThreadPoolExecutor(max_workers=args.jobs) as pool:
            deltas = dict(zip(changes, pool.map(lambda change: review.diff_report(bone, package, afters[change]), changes)))
        for change in changes:
            after_private = afters[change]
            intent = intents[change]
            _, tests = review.test_text(bone, after_private)
            visible = "# The package's tests, run on the package after the change\n# (the output of `bone test`)\n\n" + tests
            text_diff = review.text_diff(package, after_private)
            delta = deltas[change]
            sizes.append({"package": name, "change": change, "diff_bytes": len(text_diff.encode("utf-8")),
                          "report_bytes": len(delta.encode("utf-8"))})
            for arm in review.ARMS:
                for model in review.MODELS:
                    for repetition in review.REPETITIONS:
                        run_id = "%s/%s/%d/%s/%s" % (arm, model, repetition, name, change)
                        if args.only and run_id not in args.only:
                            continue
                        run_dir = out / run_id
                        run_dir.mkdir(parents=True)
                        review.write_text(run_dir / "cheatsheet.md", cheatsheet)
                        review.write_text(run_dir / "task.md", "# A proposed change\n\nThe author of the change states its intent:\n\n" + intent)
                        review.write_text(run_dir / "visible-tests.txt", visible)
                        if arm in ("source", "both"):
                            review.copy_package(package, run_dir / "source")
                            review.write_text(run_dir / "changes.diff", text_diff)
                            files, tools, except_show = SOURCE_FILES, "", ""
                        if arm in ("contract", "both"):
                            review.write_text(run_dir / "delta.txt", delta)
                            review.write_text(run_dir / "delta-guide.md", guide)
                            for module, text in contracts.items():
                                review.write_text(run_dir / "contracts" / (module + ".txt"), text)
                            log = run_dir / "tool-calls.log"
                            review.write_text(log, "")
                            script = SHOW_SCRIPT.format(bone=bone, log=str(log), versions={
                                "before": str(before_private), "after": str(after_private)})
                            review.write_text(run_dir / "show", script)
                            make_executable(run_dir / "show")
                            files = CONTRACT_FILES if arm == "contract" else BOTH_FILES
                            tools = SHOW_TOOL.format(no_source=NO_SOURCE if arm == "contract" else "")
                            except_show = " except `./show`"
                        review.write_text(run_dir / "INSTRUCTIONS.md", INSTRUCTIONS.format(
                            run_dir=run_dir, files=files, tools=tools, except_show=except_show))
                        review.write_json(run_dir / "answer.json", {"decision": "", "at_fault": "", "reason": "", "notes": ""})
                        runs.append({"id": run_id, "arm": arm, "model": model, "repetition": repetition,
                                     "package": name, "change": change, "dir": run_id})
    manifest = {"materials": str(review.MATERIALS), "bone": bone, "runs": runs, "dry_run": dry, "changes": sizes}
    status, version, _ = review.run([bone, "--version"])
    manifest["bone_version"] = version.strip()
    status, commit, _ = review.run(["git", "rev-parse", "HEAD"], cwd=review.MATERIALS)
    manifest["commit"] = commit.strip() if status == 0 else None
    status, dirty, _ = review.run(["git", "status", "--porcelain", "--", "."], cwd=review.MATERIALS)
    manifest["materials_uncommitted"] = bool(dirty.strip()) if status == 0 else None
    review.write_json(out / "manifest.json", manifest)
    print("prepared %d runs in %s%s" % (len(runs), out, " (dry run: %s)" % ", ".join(dry) if dry else ""))
    if manifest["materials_uncommitted"]:
        print("warning: the materials have uncommitted changes; commit them before any subject run")
    return 0


if __name__ == "__main__":
    sys.exit(main())
