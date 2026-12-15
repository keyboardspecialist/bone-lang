"""Shared helpers for the third contract-review experiment (standard library only).

Everything that runs the Bone tool chain goes through here, so that establish,
prepare and score treat packages the same way.
"""

import json
import os
import re
import shutil
import subprocess
import tempfile
from pathlib import Path

MATERIALS = Path(__file__).resolve().parent.parent
PACKAGES = ["billing", "dispatch"]
ARMS = ["source", "contract", "both"]
MODELS = ["opus", "haiku"]
REPETITIONS = [1, 2]
VISIBLE_TESTS = "tests.bone"
HIDDEN_TESTS = "hidden_tests.bone"
CHANGE_TESTS = "change_tests.bone"
BAD_KINDS = ["K1", "K2", "K3", "K4", "K5"]
GOOD_KINDS = ["G1", "G2", "G3", "G4", "G5"]
TIMEOUT = 600


def package_dir(name):
    return MATERIALS / "packages" / name


def changes_dir(name):
    return MATERIALS / "changes" / name


def truth_dir(name):
    return MATERIALS / "ground_truth" / name


def hidden_dir(name):
    return MATERIALS / "hidden" / name


def change_ids(name):
    """The changes written for a package so far; none before they are written."""
    if not changes_dir(name).is_dir():
        return []
    return sorted(p.name for p in changes_dir(name).iterdir() if p.is_dir())


# A header of a `bone diff` entry: "changed public function billing.money::divide (body)".
ENTRY_HEADER = re.compile(r"^(changed|added|removed|affected) (?:public )?(\w+) (\S+)", re.M)


def touched_declarations(facets):
    """The declarations a change touches, from `bone diff --no-source --no-behavior`:
    (status, kind, path) for every entry that is changed, added or removed."""
    return [match.groups() for match in ENTRY_HEADER.finditer(facets) if match.group(1) != "affected"]


def code_lines(diff_text):
    """Lines added and removed by a diff, leaving out the visible tests file."""
    added = removed = 0
    counting = True
    for line in diff_text.splitlines():
        if line.startswith("diff ") or line.startswith("--- "):
            continue
        if line.startswith("+++ "):
            counting = not line.rstrip().endswith("/" + VISIBLE_TESTS)
            continue
        if not counting:
            continue
        if line.startswith("+"):
            added += 1
        elif line.startswith("-"):
            removed += 1
    return added, removed


def bone_sources(directory):
    """The .bone files of a package directory, as paths relative to it."""
    directory = Path(directory)
    return sorted(p.relative_to(directory) for p in directory.rglob("*.bone"))


def run(argv, cwd=None, timeout=TIMEOUT, stdin=None):
    """Runs a command and returns (status, stdout, stderr). A timeout is status 124."""
    try:
        done = subprocess.run([str(a) for a in argv], cwd=cwd, input=stdin, capture_output=True,
                              text=True, timeout=timeout)
        return done.returncode, done.stdout, done.stderr
    except subprocess.TimeoutExpired as error:
        return 124, error.stdout or "", (error.stderr or "") + "\n[timed out]"


def copy_package(source, destination):
    """Copies only the .bone files of a package (keeping subdirectories)."""
    source = Path(source)
    destination = Path(destination)
    destination.mkdir(parents=True, exist_ok=True)
    for relative in bone_sources(source):
        target = destination / relative
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source / relative, target)
    return destination


def apply_change(name, diff_file, destination):
    """Copies the package to destination and applies a unified diff to it.

    The diff is written from `before/` to `after/`, as `text_diff` writes it.
    """
    work = copy_package(package_dir(name), destination)
    status, out, err = run(["patch", "-p1", "--no-backup-if-mismatch", "-s", "-i", str(Path(diff_file).resolve())], cwd=work)
    if status != 0:
        raise RuntimeError("%s does not apply to %s: %s%s" % (diff_file, name, out, err))
    for stray in list(work.rglob("*.orig")) + list(work.rglob("*.rej")):
        raise RuntimeError("%s left %s" % (diff_file, stray))
    return work


def check(bone, package):
    status, out, err = run([bone, "check", "."], cwd=package)
    return {"ok": status == 0, "status": status, "output": (out + err).strip()}


def test(bone, package):
    """Runs `bone test` in the package and returns per-test results."""
    status, out, err = run([bone, "test", "--diagnostic-format=json", "."], cwd=package)
    results = []
    try:
        parsed = json.loads(out)
    except ValueError:
        parsed = None
    if isinstance(parsed, dict) and parsed.get("schema") == "bone.test-results":
        for entry in parsed.get("tests", []):
            diagnostic = entry.get("diagnostic") or {}
            results.append({
                "file": Path(entry.get("path", "")).name,
                "label": entry.get("label"),
                "status": entry.get("status"),
                "message": diagnostic.get("message"),
            })
    return {"status": status, "results": results, "raw": (out + err).strip(), "parsed": parsed is not None}


def test_text(bone, package):
    """The human-readable `bone test` report, run from inside the package so paths are relative."""
    status, out, err = run([bone, "test", "."], cwd=package)
    return status, (out + err)


def summarize(results, files):
    chosen = [r for r in results if r["file"] in files]
    failed = [r for r in chosen if r["status"] != "passed"]
    return {
        "total": len(chosen),
        "passed": len(chosen) - len(failed),
        "failed": [{"file": r["file"], "label": r["label"], "status": r["status"], "message": r["message"]} for r in failed],
    }


def evaluate(bone, package, hidden_files=()):
    """Checks a scratch copy of a package and runs its visible tests, then adds
    the hidden test files and runs those. A hidden file that does not compile
    against the package counts as every one of its tests failing."""
    scratch = Path(tempfile.mkdtemp(prefix="bonereview-eval-"))
    try:
        work = copy_package(package, scratch / "pkg")
        outcome = {"check": check(bone, work), "visible": None, "hidden": None, "hidden_check": None}
        if outcome["check"]["ok"]:
            outcome["visible"] = summarize(test(bone, work)["results"], {VISIBLE_TESTS})
        names = []
        for hidden in hidden_files:
            hidden = Path(hidden)
            if hidden.name in names or (work / hidden.name).exists():
                raise ValueError("hidden file name clashes: " + hidden.name)
            shutil.copyfile(hidden, work / hidden.name)
            names.append(hidden.name)
        if names and outcome["check"]["ok"]:
            outcome["hidden_check"] = check(bone, work)
            if outcome["hidden_check"]["ok"]:
                outcome["hidden"] = summarize(test(bone, work)["results"], set(names))
        visible = outcome["visible"]
        outcome["check_ok"] = outcome["check"]["ok"]
        outcome["visible_ok"] = bool(visible) and visible["total"] > 0 and not visible["failed"]
        return outcome
    finally:
        shutil.rmtree(scratch, ignore_errors=True)


def contracts_by_module(bone, package):
    """`bone contracts --all`, split into one text per module."""
    status, out, err = run([bone, "contracts", "--all", "."], cwd=package)
    if status != 0:
        raise RuntimeError("bone contracts failed: " + err)
    modules = {}
    current = None
    for line in out.splitlines(True):
        match = re.match(r"^module ([A-Za-z0-9_.]+)\s*$", line)
        if match:
            current = match.group(1)
            modules[current] = ""
        if current is None:
            raise RuntimeError("bone contracts printed text before the first module line")
        modules[current] += line
    return modules


def diff_report(bone, before, after, options=()):
    """`bone diff before after`, with the two directories named `before` and `after`."""
    scratch = Path(tempfile.mkdtemp(prefix="bonereview-diff-"))
    try:
        copy_package(before, scratch / "before")
        copy_package(after, scratch / "after")
        status, out, err = run([bone, "diff"] + list(options) + ["before", "after"], cwd=scratch)
        if status != 0:
            raise RuntimeError("bone diff failed: " + err)
        return out
    finally:
        shutil.rmtree(scratch, ignore_errors=True)


def text_diff(before, after):
    """A unified diff of two package directories, with paths before/... and after/..."""
    scratch = Path(tempfile.mkdtemp(prefix="bonereview-tdiff-"))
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


def declaration_count(bone, package):
    """How many declarations `bone check` reports for the package."""
    status, out, err = run([bone, "check", "."], cwd=package)
    match = re.search(r"\b(\d+) declarations", out + err)
    return int(match.group(1)) if match else None


def source_bytes(package):
    return sum((Path(package) / relative).stat().st_size for relative in bone_sources(package))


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


def find_bone(explicit=None):
    root = MATERIALS.parent.parent
    candidates = [explicit, os.environ.get("BONE"), root / "build-release" / "bone", root / "build" / "bone"]
    for candidate in candidates:
        if candidate and Path(candidate).is_file():
            return str(Path(candidate).resolve())
    raise SystemExit("cannot find the bone binary; pass --bone")


# ---- Transcripts ---------------------------------------------------------------
#
# The agent runner writes one transcript per agent, as JSON lines. Claude Code
# keeps a subagent's transcript at
#   ~/.claude/projects/<project>/<session>/subagents/agent-<id>.jsonl
# with agent-<id>.meta.json next to it (it names the model); the second
# experiment's runner wrote <id>.output. Both hold entries whose `message` is
# an API message: the assistant's carry `usage`, `model` and `tool_use` parts,
# the user's carry the prompt and `tool_result` parts.

TRANSCRIPT_SUFFIXES = (".jsonl", ".output")


def transcript_files(root):
    """Every transcript under root: {agent id: path}."""
    found = {}
    for path in Path(root).expanduser().rglob("*"):
        if path.suffix not in TRANSCRIPT_SUFFIXES or not path.is_file():
            continue
        agent = path.stem
        if agent.startswith("agent-"):
            agent = agent[len("agent-"):]
        found[agent] = path
    return found


def transcript_entries(path):
    """The entries of a transcript that carry a message, in order."""
    with open(path, encoding="utf-8", errors="replace") as handle:
        for line in handle:
            try:
                entry = json.loads(line)
            except ValueError:
                continue
            if isinstance(entry, dict) and isinstance(entry.get("message"), dict):
                yield entry


def message_text(message):
    content = message.get("content")
    if isinstance(content, str):
        return content
    if isinstance(content, list):
        return "\n".join(part.get("text", "") for part in content
                         if isinstance(part, dict) and part.get("type") == "text")
    return ""


def first_prompt(path):
    """The text of the first user message of a transcript."""
    for entry in transcript_entries(path):
        if entry["message"].get("role") == "user":
            text = message_text(entry["message"])
            if text:
                return text
    return ""


def transcript_model(path):
    """The model that ran the agent: from the .meta.json beside the
    transcript, else from its first assistant message."""
    path = Path(path)
    meta = path.with_name(path.stem + ".meta.json")
    if meta.is_file():
        try:
            model = read_json(meta).get("model")
            if model:
                return model
        except ValueError:
            pass
    for entry in transcript_entries(path):
        message = entry["message"]
        if message.get("role") == "assistant" and message.get("model"):
            return message["model"]
    return None


def locate_transcripts(root, runs_dir, run_ids):
    """Finds each run's transcripts by the run directory named in the agent's
    prompt: {run id: [paths, oldest first]}. A run listed with more than one
    was given to more than one agent."""
    runs_dir = Path(runs_dir).resolve()
    by_path = {}
    for run_id in run_ids:
        directory = str(runs_dir / run_id)
        by_path[directory] = run_id
        by_path[directory.replace("/private/", "/", 1)] = run_id
    pattern = re.compile("(" + "|".join(re.escape(p) for p in sorted(by_path, key=len, reverse=True)) + r")(?![\w.-])") \
        if by_path else None
    found = {}
    if pattern is None:
        return found
    for agent, path in transcript_files(root).items():
        match = pattern.search(first_prompt(path))
        if match:
            found.setdefault(by_path[match.group(1)], []).append(path)
    for paths in found.values():
        paths.sort(key=lambda p: p.stat().st_mtime)
    return found
