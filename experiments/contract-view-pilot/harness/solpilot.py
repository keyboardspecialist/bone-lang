"""Shared helpers for the contract-view pilot harness (standard library only).

Everything that runs the Sol tool chain goes through here, so that prepare,
establish, score and selftest run packages the same way.
"""

import json
import os
import re
import shutil
import subprocess
import tempfile
from pathlib import Path

MATERIALS = Path(__file__).resolve().parent.parent
PACKAGES = ["stock_allocation", "room_booking", "timesheet"]
VISIBLE_TESTS = "tests.sol"
HIDDEN_TESTS = "hidden_tests.sol"
MAINTENANCE_TESTS = "maintenance_tests.sol"
ARMS = ["source", "contract"]
TIMEOUT = 300


def package_dir(name):
    return MATERIALS / "packages" / name


def tasks_dir(name):
    return MATERIALS / "tasks" / name


def truth_dir(name):
    return MATERIALS / "ground_truth" / name


def hidden_dir(name):
    return MATERIALS / "hidden" / name


def review_ids(name):
    return sorted(p.name for p in (tasks_dir(name) / "reviews").iterdir() if p.is_dir())


def maintenance_ids(name):
    return sorted(p.name for p in (tasks_dir(name) / "maintenance").iterdir() if p.is_dir())


def task_names(name):
    return ["comprehension"] + ["review-" + r for r in review_ids(name)] + ["maintenance-" + m for m in maintenance_ids(name)]


def sol_sources(directory):
    """The .sol files of a package directory, as paths relative to it."""
    directory = Path(directory)
    return sorted(p.relative_to(directory) for p in directory.rglob("*.sol"))


def run(argv, cwd=None, timeout=TIMEOUT, stdin=None):
    """Runs a command and returns (status, stdout, stderr). A timeout is status 124."""
    try:
        done = subprocess.run(
            [str(a) for a in argv],
            cwd=cwd,
            input=stdin,
            capture_output=True,
            text=True,
            timeout=timeout,
        )
        return done.returncode, done.stdout, done.stderr
    except subprocess.TimeoutExpired as error:
        return 124, error.stdout or "", (error.stderr or "") + "\n[timed out]"


def copy_package(source, destination):
    """Copies only the .sol files of a package (keeping subdirectories)."""
    source = Path(source)
    destination = Path(destination)
    destination.mkdir(parents=True, exist_ok=True)
    for relative in sol_sources(source):
        target = destination / relative
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source / relative, target)
    return destination


def check(sol, package):
    status, out, err = run([sol, "check", "."], cwd=package)
    return {"ok": status == 0, "status": status, "output": (out + err).strip()}


def test(sol, package, wasm=False):
    """Runs `sol test` in the package and returns per-test results."""
    argv = [sol, "test"] + (["--wasm"] if wasm else []) + ["--diagnostic-format=json", "."]
    status, out, err = run(argv, cwd=package)
    results = []
    parsed = None
    try:
        parsed = json.loads(out)
    except ValueError:
        parsed = None
    if isinstance(parsed, dict) and parsed.get("schema") == "sol.test-results":
        for entry in parsed.get("tests", []):
            diagnostic = entry.get("diagnostic") or {}
            results.append({
                "file": Path(entry.get("path", "")).name,
                "label": entry.get("label"),
                "status": entry.get("status"),
                "message": diagnostic.get("message"),
            })
    return {"status": status, "results": results, "raw": (out + err).strip(), "parsed": parsed is not None}


def test_text(sol, package):
    """The human-readable `sol test` report, run from inside the package so paths are relative."""
    status, out, err = run([sol, "test", "."], cwd=package)
    return status, (out + err)


def summarize(results, files):
    chosen = [r for r in results if r["file"] in files]
    failed = [r for r in chosen if r["status"] != "passed"]
    return {
        "total": len(chosen),
        "passed": len(chosen) - len(failed),
        "failed": [{"label": r["label"], "status": r["status"], "message": r["message"]} for r in failed],
    }


def evaluate(sol, package, hidden_files=(), pristine_tests=None):
    """Copies package to a scratch directory, optionally restores the pristine
    visible tests, then (1) checks it and runs its visible tests, and (2) adds
    the hidden test files, checks again and runs them.

    Returns a dict with the check, visible and hidden outcomes and a verdict.
    A hidden test file that does not compile against the package counts as
    every hidden test failing.
    """
    scratch = Path(tempfile.mkdtemp(prefix="solpilot-eval-"))
    try:
        work = copy_package(package, scratch / "pkg")
        if pristine_tests is not None:
            shutil.copyfile(pristine_tests, work / VISIBLE_TESTS)
        outcome = {"check": check(sol, work), "visible": None, "hidden": None, "hidden_check": None}
        if outcome["check"]["ok"]:
            tested = test(sol, work)
            outcome["visible"] = summarize(tested["results"], {VISIBLE_TESTS})
        names = []
        for hidden in hidden_files:
            hidden = Path(hidden)
            if hidden.name in names or (work / hidden.name).exists():
                raise ValueError("hidden file name clashes: " + hidden.name)
            shutil.copyfile(hidden, work / hidden.name)
            names.append(hidden.name)
        if names and outcome["check"]["ok"]:
            outcome["hidden_check"] = check(sol, work)
            if outcome["hidden_check"]["ok"]:
                tested = test(sol, work)
                outcome["hidden"] = summarize(tested["results"], set(names))
        visible = outcome["visible"]
        hidden = outcome["hidden"]
        outcome["check_ok"] = outcome["check"]["ok"]
        outcome["visible_ok"] = bool(visible) and visible["total"] > 0 and not visible["failed"]
        outcome["hidden_ok"] = (not names) or (bool(hidden) and hidden["total"] > 0 and not hidden["failed"])
        outcome["all_ok"] = outcome["check_ok"] and outcome["visible_ok"] and outcome["hidden_ok"]
        return outcome
    finally:
        shutil.rmtree(scratch, ignore_errors=True)


def contracts_view(sol, package):
    status, out, err = run([sol, "contracts", "--all", "--targets", "."], cwd=package)
    if status != 0:
        raise RuntimeError("sol contracts failed: " + err)
    return out


def diff_report(sol, before, after):
    """`sol diff before after`, with the two directories named `before` and `after`."""
    scratch = Path(tempfile.mkdtemp(prefix="solpilot-diff-"))
    try:
        copy_package(before, scratch / "before")
        copy_package(after, scratch / "after")
        # The pilot ran with a `sol diff` that printed no source lines and did
        # not compare behavior; these options keep the delta given to subjects
        # as it was then.
        status, out, err = run([sol, "diff", "--no-source", "--no-behavior", "before", "after"], cwd=scratch)
        if status != 0:
            raise RuntimeError("sol diff failed: " + err)
        return out
    finally:
        shutil.rmtree(scratch, ignore_errors=True)


def text_diff(before, after):
    """A unified diff of two package directories, with paths before/... and after/..."""
    scratch = Path(tempfile.mkdtemp(prefix="solpilot-tdiff-"))
    try:
        copy_package(before, scratch / "before")
        copy_package(after, scratch / "after")
        status, out, err = run(["diff", "-ruN", "before", "after"], cwd=scratch)
        if status not in (0, 1):
            raise RuntimeError("diff failed: " + err)
        # Drop the file timestamps so that the diff is the same on every run.
        return "".join(re.sub(r"^((?:---|\+\+\+) \S+)\t.*$", r"\1", line) for line in out.splitlines(True))
    finally:
        shutil.rmtree(scratch, ignore_errors=True)


def apply_patch(sol, package, patch_file, dry_run=False):
    argv = [sol, "patch"] + (["--dry-run"] if dry_run else []) + [".", str(Path(patch_file).resolve())]
    status, out, err = run(argv, cwd=package)
    return {"ok": status == 0, "status": status, "output": (out + err).strip()}


def read_json(path):
    with open(path, encoding="utf-8") as handle:
        return json.load(handle)


def write_json(path, value):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    with open(path, "w", encoding="utf-8") as handle:
        json.dump(value, handle, indent=2, sort_keys=False)
        handle.write("\n")


def write_text(path, text):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    with open(path, "w", encoding="utf-8") as handle:
        handle.write(text)


def find_sol(explicit=None):
    candidates = [explicit, os.environ.get("SOL"), MATERIALS.parent.parent / "build" / "sol"]
    for candidate in candidates:
        if candidate and Path(candidate).is_file():
            return str(Path(candidate).resolve())
    raise SystemExit("cannot find the sol binary; pass --sol")
