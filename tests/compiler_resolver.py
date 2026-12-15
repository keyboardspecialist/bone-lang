#!/usr/bin/env python3
"""Checks the resolver in compiler/ against the C compiler.

    compiler_resolver.py --bone build/bone [--wasm]

The Bone resolver loads and resolves every Bone file of the program corpus,
the examples, the prelude and compiler/ itself, each on its own as
`bone check FILE` takes it, and every directory of the corpus and the
examples that holds Bone files, and compiler/, as `bone check DIRECTORY`
takes it: a package with its dependencies. For each, its result must be the
C compiler's up to the end of name resolution: both fail to load, or both
report the same errors of the lexer and the parser, or both report the same
errors of the resolver, all of them and in order, in file, line, column, code
and message, or neither does. The C compiler checks types only when the
resolver reports nothing, so its errors are the resolver's when every one of
them comes from the resolver, and the resolver reported none otherwise.

For every package that the C compiler checks without errors, the references
the Bone resolver finds must be those `bone inspect` lists: each declaration's
name, each import, each name in an expression and each type, trait and bound
that refers to a declaration, and each name that refers to a local, with the
local's kind, name and owner. The program runs in WebAssembly with --wasm,
else in the interpreter, and the time it takes is printed.
"""

import argparse
import glob
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PACKAGE = os.path.join(ROOT, "compiler")

# The C resolver's codes (src/hir.c). The type checker reports BONE-RESOLVE-002
# and BONE-MATCH-003 too, with other words.
RESOLVER_CODES = ("BONE-RESOLVE-", "BONE-ENTRY-001", "BONE-ENTRY-002", "BONE-IDENTITY-",
                  "BONE-MATCH-003")
LOADER_CODES = ("BONE-LEX-", "BONE-PARSE-", "BONE-PACKAGE-")


def files(root):
    paths = (glob.glob(os.path.join(root, "tests", "programs", "*", "*.bone"))
             + glob.glob(os.path.join(root, "tests", "programs", "*", "*", "*.bone"))
             + glob.glob(os.path.join(root, "examples", "*", "*.bone"))
             + glob.glob(os.path.join(root, "compiler", "*.bone"))
             + [os.path.join(root, "src", "prelude.bone")])
    return sorted(os.path.relpath(path, root) for path in paths)


def packages(root):
    found = set()
    for top in ("tests/programs", "examples"):
        for directory, _, names in os.walk(os.path.join(root, top)):
            if any(name.endswith(".bone") for name in names):
                found.add(os.path.relpath(directory, root))
    found.add("compiler")
    return sorted(found)


DECLARATION = re.compile(rb"^(@|public |private |function |record |enum |type |capability |trait "
                         rb"|implementation |test )")


def without_import(text):
    """text without its first `use` line, so that what it imports is not
    found."""
    lines = text.split(b"\n")
    for index, line in enumerate(lines):
        if line.startswith(b"use "):
            return b"\n".join(lines[:index] + lines[index + 1:])
    return text


def doubled(text):
    """text with its last declaration written twice, so that its name and
    identity are taken."""
    lines = text.split(b"\n")
    for index in range(len(lines) - 1, -1, -1):
        if DECLARATION.match(lines[index]) and (index == 0 or not DECLARATION.match(lines[index - 1])):
            return text + b"\n" + b"\n".join(lines[index:])
    return text


def altered(directory, change):
    """A copy below directory of the files the units are made of, each
    changed by change, and of the prelude."""
    for top in ("tests/programs", "examples", "compiler"):
        shutil.copytree(os.path.join(ROOT, top), os.path.join(directory, top),
                        ignore=shutil.ignore_patterns("*.stdout", "*.stderr", "*.json"))
        for below, _, names in os.walk(os.path.join(directory, top)):
            for name in names:
                if name.endswith(".bone"):
                    full = os.path.join(below, name)
                    with open(full, "rb") as handle:
                        text = handle.read()
                    with open(full, "wb") as handle:
                        handle.write(change(text))
    os.makedirs(os.path.join(directory, "src"))
    shutil.copy(os.path.join(ROOT, "src", "prelude.bone"), os.path.join(directory, "src"))


def from_resolver(diagnostic):
    code = diagnostic["code"]
    message = diagnostic["message"]
    if code == "BONE-RESOLVE-002" and message.startswith("unresolved name: a bare name"):
        return False
    if code == "BONE-MATCH-003":
        return message.startswith("every alternative binds the same names")
    return code.startswith(RESOLVER_CODES)


def from_loader(diagnostic):
    # The type checker reports a pattern of a recover arm with this code.
    return (diagnostic["code"].startswith(LOADER_CODES)
            and not diagnostic["message"].startswith("a type name is not an alternative"))


def describe(diagnostic):
    location = diagnostic["locations"][0]
    return (f"{location['file']}:{location['start']['line']}:{location['start']['column']}: "
            f"error[{diagnostic['code']}]: {diagnostic['message']}")


def in_c(bone, root, unit):
    """What the C compiler makes of unit up to the end of name resolution:
    ("load",), ("parse", errors) or ("resolve", errors); whether it stopped
    at its limit of 256 diagnostics, and so reports only the first; and
    whether it checks unit without errors."""
    done = subprocess.run([bone, "check", "--diagnostic-format=json", unit],
                          capture_output=True, cwd=root)
    lines = done.stdout.decode().splitlines()
    data = json.loads(lines[0])
    limited = len(lines) > 1 and "diagnostic limit exceeded" in lines[1]
    if isinstance(data, dict):
        return ("load",), False, False
    errors = [d for d in data if d["severity"] == "error"]
    if any(from_loader(d) for d in errors):
        return ("parse", [describe(d) for d in errors]), limited, False
    if errors and all(from_resolver(d) for d in errors):
        return ("resolve", [describe(d) for d in errors]), limited, False
    return ("resolve", []), False, done.returncode == 0


def in_bone(bone, wasm, root, units, references):
    """What the Bone resolver makes of each unit, its references when asked
    for, and the time it takes."""
    results = {}
    found = {}
    elapsed = 0.0
    # A run takes at most 256 arguments.
    for first in range(0, len(units), 250):
        command = [bone, "run"] + (["--wasm"] if wasm else []) + [
            PACKAGE, "--dir=source=" + root, "--dir=prelude=" + os.path.join(ROOT, "src"), "--",
            "--references" if references else "--resolve"] + units[first:first + 250]
        start = time.monotonic()
        done = subprocess.run(command, capture_output=True)
        elapsed += time.monotonic() - start
        if done.returncode != 0:
            raise RuntimeError(f"bone run compiler exited with {done.returncode}: "
                               f"{done.stderr.decode(errors='replace')}")
        lines = done.stdout.decode().split("\n")
        at = 0
        while at < len(lines) and lines[at]:
            _, unit, verdict, *rest = lines[at].split(" ", 3)
            at += 1
            if verdict == "load":
                results[unit] = ("load",)
                continue
            count = int(rest[0])
            listed = lines[at:at + count]
            at += count
            if verdict == "references":
                found[unit] = sorted(listed)
            else:
                results[unit] = (verdict, listed)
    return results, found, elapsed


def inspected(bone, root, unit):
    """The references `bone inspect` lists for unit, outside the prelude, as
    the Bone resolver prints them."""
    done = subprocess.run([bone, "inspect", unit], capture_output=True, cwd=root)
    artifacts = json.loads(done.stdout)["artifacts"]
    syntax = artifacts["syntax"]
    hir = artifacts["hir"]

    def place(span):
        return f"{span['file']} {span['start']}"

    declared = {}
    for definition in hir["definitions"]:
        index = int(definition["syntaxDeclaration"].split(":")[1])
        declared[definition["semanticId"]] = place(syntax["declarations"][index]["span"])
    lines = []
    kinds = {"declaration": "declaration", "import": "import", "expression": "expression",
             "type": "type", "trait": "trait", "bound": "bound"}
    for occurrence in hir["occurrences"]:
        if occurrence["span"]["file"] == "<prelude>":
            continue
        lines.append(f"{kinds[occurrence['kind']]} {place(occurrence['span'])} -> "
                     f"{declared[occurrence['target']]}")
    locals_ = {local["id"]: local for local in hir["locals"]}
    expressions = {expression["id"]: expression for expression in syntax["expressions"]}
    for resolution in hir["expressionResolutions"]:
        if resolution["kind"] != "local":
            continue
        span = expressions[resolution["expression"]]["span"]
        if span["file"] == "<prelude>":
            continue
        local = locals_[resolution["target"]]
        lines.append(f"local {place(span)} -> {local['kind']} {local['name']} "
                     f"{declared[local['owner']]}")
    return sorted(lines)


def compare(bone, wasm, root, label, references):
    """Compares the two resolvers on every unit below root; the failures."""
    failures = []
    for kind, units, listing in [("files", files(root), False), ("packages", packages(root), references)]:
        got, found, elapsed = in_bone(bone, wasm, root, units, listing)
        stages = {"load": 0, "parse": 0, "resolve": 0}
        errors = 0
        clean = 0
        alike = 0
        checked = 0
        for unit in units:
            expected, limited, checks = in_c(bone, root, unit)
            stages[expected[0]] += 1
            if expected[0] == "resolve":
                errors += len(expected[1])
                clean += not expected[1]
            result = got.get(unit)
            if limited and result is not None and len(result) == 2:
                # The C compiler reports the first 256 and stops.
                result = (result[0], result[1][:len(expected[1])])
            if result == expected:
                alike += 1
            else:
                failures.append(f"{label} {unit}:\n  C: {expected!r:.2000}\n  Bone: {got.get(unit)!r:.2000}")
            if listing and checks:
                checked += 1
                wanted = inspected(bone, root, unit)
                if found.get(unit) != wanted:
                    have = found.get(unit, [])
                    missing = sorted(set(wanted) - set(have))[:10]
                    extra = sorted(set(have) - set(wanted))[:10]
                    failures.append(f"{label} {unit}: references differ\n  only in C: {missing}\n"
                                    f"  only in Bone: {extra}")
        print(f"{label} {kind}: {alike}/{len(units)} alike ({stages['load']} not loaded, "
              f"{stages['parse']} rejected by the parser, {stages['resolve'] - clean} by the "
              f"resolver with {errors} errors, {clean} resolved) in {elapsed:.2f} s"
              + (f"; references alike in {checked - len([f for f in failures if 'references' in f])}"
                 f"/{checked} packages" if listing else ""))
    return failures


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--bone", required=True)
    parser.add_argument("--wasm", action="store_true")
    options = parser.parse_args()
    bone = os.path.abspath(options.bone)

    print("wasm" if options.wasm else "interpreter")
    failures = compare(bone, options.wasm, ROOT, "corpus", True)
    for label, change in [("unimported", without_import), ("doubled", doubled)]:
        with tempfile.TemporaryDirectory() as directory:
            altered(directory, change)
            failures += compare(bone, options.wasm, directory, label, False)
    for failure in failures:
        print(failure, file=sys.stderr)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
