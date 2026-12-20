#!/usr/bin/env python3
"""The resolver in compiler/ against the C compiler: what compiler_checks.py
compares after name resolution.

The Bone resolver loads and resolves every Bone file of the program corpus,
the examples, the prelude and compiler/ itself, each on its own as
`bone check FILE` takes it, and every directory of the corpus and the
examples that holds Bone files or a manifest, and compiler/, as `bone check
DIRECTORY` takes it: a package with its dependencies. For each, its result must be the
C compiler's, as recorded (recorded.py), up to the end of name resolution:
both fail to load with the same message, or both report the same errors of
the lexer and the parser, or both report the same errors of the resolver,
all of them and in order, in file, line, column, code and message, or
neither does. The C compiler checks types only when the resolver reports
nothing, so its errors are the resolver's when every one of them comes from
the resolver, and the resolver reported none otherwise.
"""

import glob
import os
import re
import shutil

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
            # A package's directory may hold no Bone file of its own, only
            # a manifest and subdirectories.
            if "bone.package" in names or any(name.endswith(".bone") for name in names):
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
    # The type checker reports a pattern of a recover arm with this code;
    # the parser reports `result` and `old` in a lambda in a contract.
    if diagnostic["code"] == "BONE-CONTRACT-003":
        return diagnostic["message"].endswith("is not available inside a lambda, even one written in a contract")
    return (diagnostic["code"].startswith(LOADER_CODES)
            and not diagnostic["message"].startswith("a type name is not an alternative"))


def describe(diagnostic):
    location = diagnostic["locations"][0]
    return (f"{location['file']}:{location['start']['line']}:{location['start']['column']}: "
            f"error[{diagnostic['code']}]: {diagnostic['message']}")


def in_c(verdict):
    """What the C compiler made of a unit up to the end of name resolution,
    from its recorded verdict: ("load", message), ("parse", errors) or
    ("resolve", errors); and whether it stopped at its limit of 256
    diagnostics, and so reports only the first."""
    data = verdict.data
    if isinstance(data, dict):
        return ("load", data["message"]), False
    if any(from_loader(d) for d in data):
        return ("parse", [describe(d) for d in data]), verdict.limited
    if data and all(from_resolver(d) for d in data):
        return ("resolve", [describe(d) for d in data]), verdict.limited
    return ("resolve", []), False


def in_bone(sections):
    """What the Bone resolver makes of a unit, from the sections the
    compiler printed for it, or None when it printed nothing."""
    if sections is None:
        return None
    if "load" in sections:
        return ("load", sections["load"])
    for verdict in ("parse", "resolve"):
        if verdict in sections:
            return (verdict, sections[verdict])
    return None


def compare(label, kind, units, bone, c):
    """Compares the two resolvers on units, the files or the packages of a
    tree: bone maps each unit to the sections the Bone compiler printed for
    it, c to what the C compiler made of it (see compiler_checks.py). Prints
    the counts; returns the failures."""
    failures = []
    stages = {"load": 0, "parse": 0, "resolve": 0}
    errors = 0
    clean = 0
    alike = 0
    for unit in units:
        expected, limited = c[unit]["resolver"]
        sections = bone.get(unit)
        stages[expected[0]] += 1
        if expected[0] == "resolve":
            errors += len(expected[1])
            clean += not expected[1]
        got = in_bone(sections)
        result = got
        if limited and result is not None and result[0] != "load":
            # The C compiler reports the first 256 and stops.
            result = (result[0], result[1][:len(expected[1])])
        if result == expected:
            alike += 1
        else:
            failures.append(f"{label} {unit}:\n  C: {expected!r:.2000}\n  Bone: {got!r:.2000}")
    print(f"{label} {kind}: {alike}/{len(units)} alike ({stages['load']} not loaded, "
          f"{stages['parse']} rejected by the parser, {stages['resolve'] - clean} by the "
          f"resolver with {errors} errors, {clean} resolved)")
    return failures
