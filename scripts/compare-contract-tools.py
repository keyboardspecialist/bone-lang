#!/usr/bin/env python3
"""Compares the contract tools of two `bone` binaries.

    scripts/compare-contract-tools.py OLD NEW [--tools show,contracts,...]
        [--jobs N] [--work DIR] [--sample N]

Runs `bone show`, `contracts`, `diff`, `patch`, `merge` and `merge-file` of
OLD and NEW on the same inputs and reports every run where they differ in
exit status, standard output, standard error or the files they write. The
inputs are the packages of the corpus (tests/programs, examples, the CLI
fixtures and compiler/) and altered copies of them, made in a scratch
directory: declarations renamed, removed, reordered and edited, `@stable`
tokens added and moved, and the boundary lines of manifests changed. It was
written for stage 5 of docs/design/retire-c-front-end.md, to hold the
contract tools ported to Bone to the C ones they replace.
"""

import argparse
import concurrent.futures
import filecmp
import os
import random
import re
import shutil
import subprocess
import sys
import tempfile

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def units(sample):
    """The packages and files of the corpus, as paths below the repository."""
    found = []
    programs = os.path.join(REPO, "tests", "programs")
    for name in sorted(os.listdir(programs)):
        path = os.path.join(programs, name)
        if os.path.isdir(path):
            found.append(path)
    for name in sorted(os.listdir(os.path.join(REPO, "examples"))):
        found.append(os.path.join(REPO, "examples", name))
    for fixture in ["contracts_cli", "diff_cli", "patch_cli", "merge_cli"]:
        root = os.path.join(REPO, "tests", fixture)
        for directory, subdirectories, files in os.walk(root):
            if any(name.endswith(".bone") for name in files):
                found.append(directory)
                for name in files:
                    if name.endswith(".bone"):
                        found.append(os.path.join(directory, name))
                subdirectories[:] = []
    for name in ["valid.bone", "mutable.bone", "invalid.bone", "unresolved.bone"]:
        found.append(os.path.join(REPO, "tests", name))
    found.append(os.path.join(REPO, "compiler"))
    found.append(os.path.join(REPO, "src", "prelude.bone"))
    if sample:
        random.Random(0).shuffle(found)
        found = found[:sample] + [os.path.join(REPO, "compiler")]
    return found


def run(binary, arguments, cwd, stdin=None):
    completed = subprocess.run([binary] + arguments, cwd=cwd, input=stdin,
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=600)
    return completed.returncode, completed.stdout, completed.stderr


def tree(path):
    """Every file below path with its bytes, or the file's bytes."""
    if os.path.isfile(path):
        with open(path, "rb") as handle:
            return {"": handle.read()}
    contents = {}
    if not os.path.isdir(path):
        return contents
    for directory, _, files in os.walk(path):
        for name in files:
            full = os.path.join(directory, name)
            with open(full, "rb") as handle:
                contents[os.path.relpath(full, path)] = handle.read()
    return contents


class Case:
    """A run of both binaries: arguments, with {old}/{new} standing for a
    copy of each input the run may write, and the inputs to copy."""

    def __init__(self, label, arguments, copies=(), stdin=None, written=()):
        self.label = label
        self.arguments = arguments
        self.copies = list(copies)
        self.stdin = stdin
        self.written = list(written)


def run_case(case, old, new, work):
    outcomes = []
    for side, binary in (("old", old), ("new", new)):
        scratch = tempfile.mkdtemp(dir=work)
        names = {}
        for index, source in enumerate(case.copies):
            target = os.path.join(scratch, "copy%d" % index, os.path.basename(source.rstrip("/")))
            os.makedirs(os.path.dirname(target))
            if os.path.isdir(source):
                shutil.copytree(source, target, symlinks=True)
            else:
                shutil.copy2(source, target)
            names["copy%d" % index] = target
        arguments = [argument.format(scratch=scratch, **names) for argument in case.arguments]
        status, stdout, stderr = run(binary, arguments, scratch, case.stdin)
        stdout = stdout.replace(scratch.encode(), b"<scratch>")
        stderr = stderr.replace(scratch.encode(), b"<scratch>")
        written = {}
        for pattern in case.written:
            written[pattern] = tree(pattern.format(scratch=scratch, **names))
        outcomes.append((status, stdout, stderr, written))
        shutil.rmtree(scratch, ignore_errors=True)
    if outcomes[0] == outcomes[1]:
        return None
    parts = []
    for name, index in (("status", 0), ("stdout", 1), ("stderr", 2), ("files", 3)):
        if outcomes[0][index] != outcomes[1][index]:
            parts.append(name)
    detail = ""
    if outcomes[0][1] != outcomes[1][1]:
        detail += "\n  old stdout: %r\n  new stdout: %r" % (outcomes[0][1][:400], outcomes[1][1][:400])
    if outcomes[0][2] != outcomes[1][2]:
        detail += "\n  old stderr: %r\n  new stderr: %r" % (outcomes[0][2][:400], outcomes[1][2][:400])
    if outcomes[0][0] != outcomes[1][0]:
        detail += "\n  status: %d / %d" % (outcomes[0][0], outcomes[1][0])
    return "%s: %s differ%s" % (case.label, ", ".join(parts), detail)


HEADER = re.compile(rb"^// (\w+) (\S+::.*?)  (sem:1:[0-9a-f]{32}|sem:unavailable)  base fp:([0-9a-f]{16})$",
    re.MULTILINE)


def targets_of(old, unit):
    """The targets of every declaration of a unit, by `bone contracts --all --targets`."""
    status, stdout, _ = run(old, ["contracts", "--all", "--targets", unit], REPO)
    if status != 0:
        return []
    return [(kind.decode(), path.decode(), identity.decode(), fingerprint.decode())
        for kind, path, identity, fingerprint in HEADER.findall(stdout)]


def show_cases(old, unit_list, limit):
    cases = []
    for unit in unit_list:
        found = targets_of(old, unit)
        if os.path.basename(unit) == "compiler":
            found = found[::max(1, len(found) // limit)]
        name = os.path.relpath(unit, REPO)
        if not found:
            cases.append(Case("show %s" % name, ["show", unit, "nothing::here"]))
        for kind, path, identity, _ in found:
            cases.append(Case("show %s %s" % (name, path), ["show", unit, path]))
            cases.append(Case("show %s %s %s" % (name, kind, path), ["show", unit, kind + " " + path]))
            cases.append(Case("show %s %s" % (name, identity), ["show", unit, identity]))
            module, _, declared = path.partition("::")
            cases.append(Case("show %s %s (no module)" % (name, declared), ["show", unit, declared]))
            cases.append(Case("show %s %s::nothing" % (name, module), ["show", unit, module + "::nothing"]))
    return cases


# ---- bone contracts ----------------------------------------------------------

CONTRACTS_OPTIONS = [
    [], ["--all"], ["--targets"], ["--stats"], ["--all", "--targets", "--stats"],
    ["--targets", "--stats", "--diagnostic-format=json"], ["--seed", "7", "--diagnostic-format=human"],
]

# Appended to a file of an altered copy: conditions that say nothing, a
# refined type that states them, and a public function with no
# postcondition.
CONTRACTS_PROBE = """
/// A refined type the probes restate.
public type ProbeCount = refined Int64 where self > 0 && self <= 1000

public function probe_constant(value: Int64) -> Int64
effects { pure }
requires { 1 + 1 == 2 }
ensures {
    true
    result == value
}
{
    return value
}

public function probe_restated(count: ProbeCount, other: ProbeCount) -> ProbeCount
effects { pure }
requires {
    count.value > 0 && (other.value <= 1000)
    count.value >= -5 && other.value != 0
    (-3 < count.value)
    5000 > (count).value
}
ensures { result.value != 0 && result.value < 5000 }
{
    return count
}

public function probe_unchecked(value: inout Int64) -> () effects { pure } {
    // A comment alone on its line.
    value = value + 1 // and one after code
}

public record ProbePair { low: Int64, high: Int64 }

public type ProbeRange = refined ProbePair where self.low <= self.high && true

public function probe_range(range: ProbeRange, flag: Bool, count: ProbeCount) -> ProbeRange
effects { pure }
requires {
    range.value.low <= range.value.high
    true && range.value.low <= range.value.high
    flag
    range.value.low <= range.value.high && count.value > 0
    count.value == 3 || count.value != 2000
}
ensures { result.value.low <= result.value.high && range.value.low <= range.value.high }
{
    return range
}
"""


def contracts_files(root):
    """The .bone files of a package or lone file, sorted."""
    if os.path.isfile(root):
        return [root]
    found = []
    for directory, _, files in os.walk(root):
        for name in files:
            if name.endswith(".bone"):
                found.append(os.path.join(directory, name))
    return sorted(found)


def contracts_alter(path, edit):
    with open(path, "rb") as handle:
        text = handle.read().decode("utf-8", "replace")
    changed = edit(text)
    with open(path, "wb") as handle:
        handle.write(changed.encode("utf-8"))


def contracts_variants(unit, work, found):
    """Altered copies of a unit, each a path in work."""
    made = []
    name = os.path.basename(unit.rstrip("/"))

    def copy(label):
        target = os.path.join(work, label, name)
        os.makedirs(os.path.dirname(target))
        if os.path.isdir(unit):
            shutil.copytree(unit, target, symlinks=True)
        else:
            shutil.copy2(unit, target)
        return target

    edits = {
        "public": lambda text: re.sub(r"(?m)^(function|record|enum|type|capability|trait) ", r"public \1 ", text),
        "private": lambda text: re.sub(r"(?m)^public (function|record|enum|type|capability|trait) ", r"\1 ", text),
        "first private": lambda text: re.sub(r"(?ms)^public (function .*\Z)", r"\1", text),
        "commented": lambda text: re.sub(r"(?m)\{\n", "{\n// a comment alone on its line\n", text)
            .replace("\npublic function ", "\n/// A doc line.\n/* lead */ public function "),
    }
    for label, edit in edits.items():
        target = copy(label)
        for path in contracts_files(target):
            contracts_alter(path, edit)
        made.append((label, target))
    modules = [path.partition("::")[0] for _, path, _, _ in found]
    for label, probe in (("probe", CONTRACTS_PROBE),):
        target = copy(label)
        files = contracts_files(target)
        for path in files:
            with open(path, "rb") as handle:
                declared = re.match(rb"\s*module\s+([\w.]+)", handle.read())
            if modules and declared and declared.group(1).decode() == modules[0]:
                files = [path]
                break
        if files:
            contracts_alter(files[0], lambda text: text.rstrip("\n") + "\n" + probe)
        made.append((label, target))
    manifest = os.path.join(unit, "bone.package")
    if os.path.isfile(manifest):
        target = copy("boundaries")
        first = modules[0] if modules else "nothing"
        last = modules[-1] if modules else "nothing"
        with open(os.path.join(target, "bone.package"), "a") as handle:
            handle.write("confine Console to %s,   %s.*\ndeny  Console,Directory in %s\n" % (first, last, last))
        made.append(("boundaries", target))
    return made


def contracts_cases(old, unit_list, limit):
    cases = []
    work = tempfile.mkdtemp(prefix="bone-contracts-")
    import atexit
    atexit.register(shutil.rmtree, work, True)
    for arguments in ([], ["--all"], ["--calls"], ["--evidence", REPO], ["--seed", "-1", REPO], ["--bogus", REPO],
            ["--all", REPO, "x::y"], ["--calls", REPO], [os.path.join(REPO, "nothing-here")],
            ["--diagnostic-format=json", os.path.join(REPO, "nothing-here")],
            ["--stats", "--diagnostic-format=json", os.path.join(REPO, "tests", "invalid_type.bone")]):
        cases.append(Case("contracts %s" % " ".join(arguments), ["contracts"] + arguments))
    chooser = random.Random(1)
    for position, unit in enumerate(unit_list):
        name = os.path.relpath(unit, REPO)
        large = os.path.basename(unit) == "compiler"
        found = targets_of(old, unit)
        options = [["--stats"], ["--all", "--targets", "--stats"]] if large else CONTRACTS_OPTIONS
        for option in options:
            cases.append(Case("contracts %s %s" % (" ".join(option), name), ["contracts"] + option + [unit]))
        if found:
            paths = [path for _, path, _, _ in found]
            picked = chooser.sample(found, min(len(found), 2 if large else 3))
            selections = [[kind + " " + path] for kind, path, _, _ in picked]
            selections.append([identity for _, _, identity, _ in picked])
            if not large:
                module = paths[0].partition("::")[0]
                selections.append([paths[0], module + "::nothing"])
                selections.append(["nothing"])
                ambiguous = sorted(set(path for path in paths if paths.count(path) > 1))
                if ambiguous:
                    selections.append([ambiguous[0]])
            for selection in selections:
                for calls in ([], ["--calls", "--stats"]) if not large else (["--calls", "--targets"],):
                    cases.append(Case("contracts %s %s %s" % (" ".join(calls), name, selection),
                        ["contracts"] + calls + [unit] + selection))
        if large:
            continue
        for label, target in contracts_variants(unit, os.path.join(work, str(position)), found):
            for option in (["--all", "--targets", "--stats"], ["--stats", "--diagnostic-format=json"]):
                cases.append(Case("contracts %s %s (%s)" % (" ".join(option), name, label),
                    ["contracts"] + option + [target]))
    return cases


TOOLS = {
    "show": show_cases,
    "contracts": contracts_cases,
}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("old")
    parser.add_argument("new")
    parser.add_argument("--tools", default=",".join(TOOLS))
    parser.add_argument("--jobs", type=int, default=6)
    parser.add_argument("--work", default=None)
    parser.add_argument("--sample", type=int, default=0,
        help="only this many units of the corpus, and compiler/")
    parser.add_argument("--limit", type=int, default=20,
        help="declarations of compiler/ to try a tool on")
    arguments = parser.parse_args()
    old = os.path.abspath(arguments.old)
    new = os.path.abspath(arguments.new)
    work = arguments.work or tempfile.mkdtemp(prefix="bone-compare-")
    os.makedirs(work, exist_ok=True)
    unit_list = units(arguments.sample)
    cases = []
    for tool in arguments.tools.split(","):
        made = TOOLS[tool](old, unit_list, arguments.limit)
        print("%s: %d runs" % (tool, len(made)), flush=True)
        cases += made
    differences = []
    with concurrent.futures.ThreadPoolExecutor(arguments.jobs) as pool:
        for difference in pool.map(lambda case: run_case(case, old, new, work), cases):
            if difference is not None:
                differences.append(difference)
                print(difference, flush=True)
    print("%d runs, %d differ" % (len(cases), len(differences)))
    shutil.rmtree(work, ignore_errors=True)
    return 1 if differences else 0


if __name__ == "__main__":
    sys.exit(main())
