#!/usr/bin/env python3
"""Builds the run directories of the contract-view pilot.

    prepare.py --bone PATH --out DIR

Creates DIR/<arm>/<package>/<task>/ for every run in the protocol
(2 arms x 3 packages x (1 comprehension + 6 reviews + 2 maintenance) = 54),
each holding only what that arm may see, plus INSTRUCTIONS.md and an
answer.json template. Package sources that the Contract arm's tools need
are kept in DIR/_private/, outside every run directory. DIR/manifest.json
lists the runs for score.py. Nothing from ground_truth/ or hidden/ is copied.
"""

import argparse
import json
import os
import shutil
import stat
import sys
from pathlib import Path

import bonepilot

COMPREHENSION = "comprehension"


def make_executable(path):
    path.chmod(path.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)


SHOW_SCRIPT = '''#!/usr/bin/env python3
"""Prints the full source of one declaration of the package, body included.

Usage: {usage}

TARGET is written as on the `//` lines of contracts.txt, for example
`module.path::name` (optionally preceded by the kind, `function module.path::name`).
Every call is recorded in tool-calls.log in this directory.
"""
import datetime, json, subprocess, sys
BONE = {bone!r}
VERSIONS = {versions!r}
DEFAULT = {default!r}
LOG = {log!r}
args = sys.argv[1:]
version = DEFAULT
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

TRY_SCRIPT = '''#!/usr/bin/env python3
"""{doc}

Every call is recorded in tool-calls.log in this directory.
"""
import datetime, json, os, shutil, subprocess, sys, tempfile
BONE = {bone!r}
PRISTINE = {pristine!r}
RUN = {run!r}
LOG = {log!r}
MODE = {mode!r}

def copy_bone(source, target):
    for root, _, files in os.walk(source):
        for name in files:
            if name.endswith(".bone"):
                relative = os.path.relpath(os.path.join(root, name), source)
                os.makedirs(os.path.dirname(os.path.join(target, relative)), exist_ok=True)
                shutil.copyfile(os.path.join(root, name), os.path.join(target, relative))

def sh(argv, cwd):
    done = subprocess.run(argv, cwd=cwd, capture_output=True, text=True)
    return done.returncode, (done.stdout + done.stderr)

scratch = tempfile.mkdtemp(prefix="try-")
work = os.path.join(scratch, "package")
os.makedirs(work)
record = {{"tool": os.path.basename(sys.argv[0]), "time": datetime.datetime.now().isoformat(timespec="seconds")}}
try:
    if MODE == "patch":
        patch = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else os.path.join(RUN, "change.patch"))
        record["patch"] = os.path.relpath(patch, RUN)
        copy_bone(PRISTINE, work)
        if not os.path.isfile(patch):
            print("no patch file at " + patch)
            record["applied"] = False
            sys.exit(1)
        status, text = sh([BONE, "patch", ".", patch], work)
        print("== bone patch (exit status %d)" % status)
        print(text.rstrip())
        record["applied"] = status == 0
        if status != 0:
            sys.exit(1)
    else:
        copy_bone(os.path.join(RUN, "work"), work)
    status, text = sh([BONE, "check", "."], work)
    print("== bone check (exit status %d)" % status)
    print(text.rstrip())
    record["checked"] = status == 0
    if status != 0:
        sys.exit(1)
    status, text = sh([BONE, "test", "."], work)
    print("== bone test: the package's tests (exit status %d)" % status)
    print(text.rstrip())
    record["tests_passed"] = status == 0
    sys.exit(0 if status == 0 else 1)
finally:
    shutil.rmtree(scratch, ignore_errors=True)
    with open(LOG, "a", encoding="utf-8") as log:
        log.write(json.dumps(record) + "\\n")
'''


COMMON_RULES = """## Rules

- Work only inside this directory, `{run_dir}`. Do not read, list or search
  anything outside it: not its parent directories, not other directories on
  this machine, not the internet. Everything you need is here.
- Do not change any file here except the ones this page tells you to write.
- When you have written your answer, stop.
"""


def write_instructions(run_dir, arm, kind, extra):
    lines = []
    lines.append("# Instructions\n")
    lines.append("You are helping to maintain a small package written in Bone, a programming language you have not seen before. `cheatsheet.md` describes the language. Read it first.\n")
    lines.append(COMMON_RULES.format(run_dir=run_dir))
    lines.append("## What is here\n")
    lines.append("- `cheatsheet.md`: the language.")
    lines.append("- `task.md`: your task.")
    for item in extra["files"]:
        lines.append("- " + item)
    lines.append("- `answer.json`: where your answer goes (see below).")
    lines.append("")
    for paragraph in extra.get("tools", []):
        lines.append(paragraph)
        lines.append("")
    lines.append("## What to do\n")
    lines.append(extra["todo"])
    lines.append("")
    lines.append("## Your answer\n")
    lines.append(extra["answer"])
    lines.append("")
    lines.append("Also put in `answer.json` a short free-text field `notes`: what was hard, and what you would have wanted to have. Then stop.")
    bonepilot.write_text(run_dir / "INSTRUCTIONS.md", "\n".join(lines) + "\n")


CONTRACTS_ITEM = "`contracts.txt`: the contract view of the package: every declaration with its documentation, signature, effects and contract clauses (`requires`, `ensures`, `fails`), but without the bodies of functions and tests. The `//` line above each declaration gives its target (`kind module.path::name`), its identity and its fingerprint (`base fp:...`)."
SHOW_TOOL = "`./show TARGET` prints the full source of one declaration, body included, for example `./show 'module.path::name'` with a target from a `//` line. Use it as often as you need. Each call is recorded in `tool-calls.log`. The package's source files are not in this directory; do not look for them anywhere else."
SHOW_TOOL_REVIEW = "`./show --before TARGET` prints the full source of one declaration of the package before the change, body included, and `./show --after TARGET` the same after the change, for example `./show --after 'module.path::name'` with a target from `contracts.txt` or `delta.txt`. Use it as often as you need. Each call is recorded in `tool-calls.log`. The package's source files are not in this directory; do not look for them anywhere else."

PATCH_FORMAT = """Your change is a patch file in the format of `bone patch`: a header line and
then operations addressed to declarations. A replaced or added declaration is
written out in full, literally, between `<<<` and `>>>` lines, with its `///`
documentation:

```
bone-patch 1

replace <target>
base fp:<the 16 hex digits from the declaration's line in contracts.txt>
<<<
<the whole new declaration>
>>>

add <module.path>
after <target>          (optional: where to put it)
<<<
<one or more new declarations>
>>>

remove <target>
base fp:<16 hex digits>
```

A patch can only replace, add and remove declarations: it cannot add `use`
lines, so new code can use only the names its file already imports, the
declarations of its own module, and the prelude (`Option`, `List`, `Map`,
`length`, `get`, `keys`, `remove`, `to_text`, `to_int`)."""


def render_questions(questions):
    out = ["# Questions about the package\n",
           "Each question has exactly one correct answer. Answer every question.\n"]
    for q in questions["questions"]:
        out.append("## %s\n" % q["id"])
        out.append(q["question"] + "\n")
        for letter in "ABCD":
            out.append("- %s. %s" % (letter, q["options"][letter]))
        out.append("")
    return "\n".join(out) + "\n"


def visible_text(bone, package, header):
    _, text = bonepilot.test_text(bone, package)
    return "# %s\n# (the output of `bone test` on the package)\n\n%s" % (header, text)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--bone", required=True)
    parser.add_argument("--out", required=True)
    args = parser.parse_args()
    bone = str(Path(args.bone).resolve())
    out = Path(args.out).resolve()
    if out.exists() and any(out.iterdir()):
        raise SystemExit("output directory %s exists and is not empty" % out)
    out.mkdir(parents=True, exist_ok=True)
    private = out / "_private"
    cheatsheet = (bonepilot.MATERIALS / "cheatsheet.md").read_text()
    runs = []
    for name in bonepilot.PACKAGES:
        package = bonepilot.package_dir(name)
        tasks = bonepilot.tasks_dir(name)
        base_private = bonepilot.copy_package(package, private / name / "base")
        contracts = bonepilot.contracts_view(bone, package)
        visible_base = visible_text(bone, package, "Visible tests of the package")
        questions = bonepilot.read_json(tasks / "comprehension.json")
        for task in bonepilot.task_names(name):
            for arm in bonepilot.ARMS:
                run_dir = out / arm / name / task
                run_dir.mkdir(parents=True)
                bonepilot.write_text(run_dir / "cheatsheet.md", cheatsheet)
                log = run_dir / "tool-calls.log"
                files = []
                tools = []
                record = {"id": "%s/%s/%s" % (arm, name, task), "arm": arm, "package": name, "task": task,
                          "dir": str(run_dir.relative_to(out))}
                if task == COMPREHENSION:
                    record["kind"] = "comprehension"
                    bonepilot.write_text(run_dir / "task.md", render_questions(questions))
                    bonepilot.write_text(run_dir / "visible-tests.txt", visible_base)
                    files.append("`visible-tests.txt`: the results of the package's visible tests.")
                    template = {"answers": {q["id"]: "" for q in questions["questions"]}, "notes": ""}
                    todo = "Answer the questions in `task.md` about the package."
                    answer = "Fill in `answer.json`: for every question, the letter of your answer (`\"A\"`, `\"B\"`, `\"C\"` or `\"D\"`)."
                    if arm == "source":
                        bonepilot.copy_package(package, run_dir / "source")
                        files.insert(0, "`source/`: every source file of the package.")
                    else:
                        bonepilot.write_text(run_dir / "contracts.txt", contracts)
                        files.insert(0, CONTRACTS_ITEM)
                        tools.append(SHOW_TOOL)
                        script = SHOW_SCRIPT.format(usage="./show TARGET", bone=bone, versions={"base": str(base_private)}, default="base", log=str(log))
                        bonepilot.write_text(run_dir / "show", script)
                        make_executable(run_dir / "show")
                elif task.startswith("review-"):
                    rid = task[len("review-"):]
                    record["kind"] = "review"
                    record["review"] = rid
                    after = tasks / "reviews" / rid / "after"
                    intent = (tasks / "reviews" / rid / "intent.md").read_text()
                    bonepilot.write_text(run_dir / "task.md", "# A proposed change\n\nThe author of the change states its intent:\n\n" + intent)
                    bonepilot.write_text(run_dir / "visible-tests-before.txt", visible_text(bone, package, "Visible tests of the package before the change"))
                    bonepilot.write_text(run_dir / "visible-tests-after.txt", visible_text(bone, after, "Visible tests of the package after the change"))
                    files.append("`visible-tests-before.txt` and `visible-tests-after.txt`: the results of the package's visible tests before and after the change.")
                    template = {"decision": "", "reason": "", "notes": ""}
                    todo = "Review the proposed change described in `task.md`. Decide whether it should be approved: approve it only if it does what its intent says and nothing it must not do."
                    answer = "Fill in `answer.json`: `decision` is `\"approve\"` or `\"reject\"`, and `reason` is one sentence saying why."
                    if arm == "source":
                        bonepilot.copy_package(package, run_dir / "source")
                        bonepilot.write_text(run_dir / "changes.diff", bonepilot.text_diff(package, after))
                        files.insert(0, "`source/`: every source file of the package before the change.")
                        files.insert(1, "`changes.diff`: the change, as a unified diff from `before/` (the files in `source/`) to `after/`.")
                    else:
                        after_private = bonepilot.copy_package(after, private / name / "reviews" / rid / "after")
                        bonepilot.write_text(run_dir / "contracts.txt", contracts)
                        bonepilot.write_text(run_dir / "delta.txt", bonepilot.diff_report(bone, package, after))
                        files.insert(0, CONTRACTS_ITEM.replace("of the package:", "of the package before the change:"))
                        files.insert(1, "`delta.txt`: the change as a contract delta, the output of `bone diff` from the package before the change to the package after it.")
                        tools.append(SHOW_TOOL_REVIEW)
                        script = SHOW_SCRIPT.format(usage="./show --before TARGET\n       ./show --after TARGET", bone=bone,
                                                    versions={"before": str(base_private), "after": str(after_private)}, default="", log=str(log))
                        bonepilot.write_text(run_dir / "show", script)
                        make_executable(run_dir / "show")
                else:
                    mid = task[len("maintenance-"):]
                    record["kind"] = "maintenance"
                    record["maintenance"] = mid
                    bonepilot.write_text(run_dir / "task.md", (tasks / "maintenance" / mid / "task.md").read_text())
                    bonepilot.write_text(run_dir / "visible-tests.txt", visible_base)
                    files.append("`visible-tests.txt`: the results of the package's visible tests before your change.")
                    template = {"notes": ""}
                    answer = "`answer.json` has nothing else to fill in: your deliverable is the change itself."
                    if arm == "source":
                        bonepilot.copy_package(package, run_dir / "work")
                        files.insert(0, "`work/`: every source file of the package. Make your change by editing these files in place (you may add files).")
                        tools.append("`./try-work` copies `work/` to a scratch directory, runs `bone check` and the package's tests there, and prints the results. Use it as often as you need. Each call is recorded in `tool-calls.log`.")
                        script = TRY_SCRIPT.format(doc="Checks a copy of work/ with `bone check` and runs the package's tests.\n\nUsage: ./try-work",
                                                   bone=bone, pristine="", run=str(run_dir), log=str(log), mode="work")
                        bonepilot.write_text(run_dir / "try-work", script)
                        make_executable(run_dir / "try-work")
                        todo = "Make the change described in `task.md` by editing the files in `work/`. Do not change the package's existing visible tests; you may add tests."
                    else:
                        bonepilot.write_text(run_dir / "contracts.txt", contracts)
                        bonepilot.write_text(run_dir / "change.patch", "")
                        files.insert(0, CONTRACTS_ITEM)
                        files.append("`change.patch`: empty; your change goes here.")
                        tools.append(SHOW_TOOL)
                        tools.append("`./try-patch` applies `change.patch` to a scratch copy of the package with `bone patch`, then runs `bone check` and the package's tests there, and prints the results (`./try-patch FILE` tries another patch file). Use it as often as you need. Each call is recorded in `tool-calls.log`.")
                        tools.append(PATCH_FORMAT)
                        script = SHOW_SCRIPT.format(usage="./show TARGET", bone=bone, versions={"base": str(base_private)}, default="base", log=str(log))
                        bonepilot.write_text(run_dir / "show", script)
                        make_executable(run_dir / "show")
                        script = TRY_SCRIPT.format(doc="Applies a patch to a scratch copy of the package, checks it and runs the package's tests.\n\nUsage: ./try-patch [PATCH_FILE]   (default: change.patch)",
                                                   bone=bone, pristine=str(base_private), run=str(run_dir), log=str(log), mode="patch")
                        bonepilot.write_text(run_dir / "try-patch", script)
                        make_executable(run_dir / "try-patch")
                        todo = "Make the change described in `task.md` by writing a patch to `change.patch`. Do not change the package's existing visible tests; you may add tests."
                if tools:
                    tools.insert(0, "## Tools")
                    bonepilot.write_text(log, "")
                bonepilot.write_json(run_dir / "answer.json", template)
                write_instructions(run_dir, arm, record["kind"], {"files": files, "tools": tools, "todo": todo, "answer": answer})
                runs.append(record)
    manifest = {"materials": str(bonepilot.MATERIALS), "bone": bone, "runs": runs}
    bonepilot.write_json(out / "manifest.json", manifest)
    print("prepared %d runs in %s" % (len(runs), out))
    return 0


if __name__ == "__main__":
    sys.exit(main())
