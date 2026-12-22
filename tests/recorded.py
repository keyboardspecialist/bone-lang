"""The recorded verdicts: what the front end must say of the corpus and its
altered copies (corpus.py). compiler_checks.py and compiler_front_end.py hold
the compiler of compiler/ to them.

The C front end recorded them before it was deleted
(docs/design/retire-c-front-end.md, section 6.3), so they are the word of a
second implementation, and stay so until a change says otherwise. Where a
verdict is no longer C's, the recording says why: its unit's line names a
reason, and tests/verdicts/reasons.txt explains the reason. Only
amend_verdicts.py writes such lines, for a reason given to it; no test and no
build writes a recording.

tests/verdicts/<tree>.txt holds one tree, its units in order. What `bone
check --diagnostic-format=json` makes of a unit (the trees checks-*):

    @ UNIT ok                      no errors
    @ UNIT load MESSAGE            the unit does not load
    @ UNIT errors                  the errors that follow, in order
    [FILE:]LINE:COLUMN: CODE: MESSAGE
      & [FILE:]LINE:COLUMN         a secondary location of the error above

FILE is left out for the unit itself and is relative to the unit's
directory otherwise (a package's directory, a file's parent), so that most
lines name no file; `<prelude>` is the prelude.

What `bone fmt --stdout` makes of a file (the trees format-*):

    @ FILE ok DIGEST               formatted; the first 16 hexadecimal
                                   digits of the SHA-256 of what it prints
    @ FILE error                   rejected, with the errors that follow
    LINE:COLUMN: error[CODE]: MESSAGE

A line that begins `@ ` is C's verdict. One that begins `@REASON ` is not:
REASON is a name of tests/verdicts/reasons.txt, whose lines are
`REASON: why the verdicts that name it are what they are`.
"""

import difflib
import hashlib
import json
import os
import posixpath
import re

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DIRECTORY = os.path.join(ROOT, "tests", "verdicts")
ERROR = re.compile(r"^(?:(.+?):)?(\d+):(\d+): (BONE-[A-Z0-9-]+): (.*)$")
SECONDARY = re.compile(r"^  & (?:(.+?):)?(\d+):(\d+)$")
HEADING = re.compile(r"^@([a-z0-9-]*) (\S+) (\S+)(?: (.*))?$")
REASONS = os.path.join(DIRECTORY, "reasons.txt")
ADVICE = ("A verdict changes only on purpose: when the new one is right by the specification, "
          "tests/README.md (Recorded verdicts) says how to amend the recording.")


def digest(formatted):
    return hashlib.sha256(formatted).hexdigest()[:16]


class Verdict:
    """What the front end makes of a unit: data, the diagnostics of `bone
    check --diagnostic-format=json` reduced to their errors (a list of
    objects in its schema), or the object of a load error; and, for a
    recorded one, the reason it is not C's, or ""."""

    def __init__(self, data, reason=""):
        self.data = data
        self.reason = reason


def location(file, line, column, role=None):
    found = {"file": file, "start": {"line": int(line), "column": int(column)}}
    if role is not None:
        found["role"] = role
    return found


def from_json(line):
    """The verdict in the line of JSON `bone check --diagnostic-format=json`
    prints for a program that loads."""
    errors = []
    for diagnostic in json.loads(line):
        if "\n" in diagnostic["message"]:
            raise ValueError("a message of more than one line: " + diagnostic["message"])
        places = diagnostic["locations"]
        first = places[0]
        kept = [location(first["file"], first["start"]["line"], first["start"]["column"])]
        kept += [location(place["file"], place["start"]["line"], place["start"]["column"], "secondary")
                 for place in places[1:]]
        errors.append({"severity": diagnostic["severity"], "code": diagnostic["code"],
                       "message": diagnostic["message"], "locations": kept})
    return Verdict(errors)


def directory_of(unit):
    return unit if not unit.endswith(".bone") else posixpath.dirname(unit)


def written(unit, place):
    """A location as a recording writes it within unit."""
    file = place["file"]
    at = f"{place['start']['line']}:{place['start']['column']}"
    if file == unit:
        return at
    if file.startswith("<"):
        return file + ":" + at
    return posixpath.relpath(file, directory_of(unit)) + ":" + at


def placed(unit, file, line, column, role=None):
    """A location read from a recording within unit."""
    if file is None:
        file = unit
    elif not file.startswith("<"):
        file = posixpath.normpath(posixpath.join(directory_of(unit), file))
    return location(file, line, column, role)


def body_lines(unit, verdict):
    """The lines a recording writes below the heading of a unit."""
    lines = []
    for error in verdict.data if isinstance(verdict.data, list) else []:
        first, *rest = error["locations"]
        lines.append(f"{written(unit, first)}: {error['code']}: {error['message']}")
        lines += [f"  & {written(unit, place)}" for place in rest]
    return lines


def said(unit, verdict):
    """A verdict as lines to compare: what it says without the unit and the
    reason."""
    if verdict is None:
        return ["nothing"]
    if isinstance(verdict.data, dict):
        return ["load " + verdict.data["message"]]
    return body_lines(unit, verdict) or ["ok"]


def heading(unit, verdict):
    if isinstance(verdict.data, dict):
        said = "load " + verdict.data["message"]
    else:
        said = "errors" if verdict.data else "ok"
    return f"@{verdict.reason} {unit} {said}"


def check_lines(verdicts):
    """The lines of a recording of verdicts, a dict from each unit to its
    Verdict."""
    lines = []
    for unit in sorted(verdicts):
        lines += [heading(unit, verdicts[unit])] + body_lines(unit, verdicts[unit])
    return lines


def parse_checks(lines):
    verdicts = {}
    current = None
    unit = None
    for line in lines:
        if line.startswith("@"):
            reason, unit, kind, rest = HEADING.match(line).groups()
            current = Verdict({"message": rest or ""} if kind == "load" else [], reason)
            verdicts[unit] = current
        elif (secondary := SECONDARY.match(line)) is not None:
            current.data[-1]["locations"].append(placed(unit, *secondary.groups(), "secondary"))
        else:
            file, line_number, column, code, message = ERROR.match(line).groups()
            current.data.append({"severity": "error", "code": code, "message": message,
                                 "locations": [placed(unit, file, line_number, column)]})
    return verdicts


def read_checks(tree):
    return parse_checks(read(tree))


class Formatted:
    """What `bone fmt` makes of a file: "ok" and the digest of what it
    prints, or "error" and the errors, each `LINE:COLUMN: error[CODE]:
    MESSAGE`; and the reason a recorded one is not C's, or ""."""

    def __init__(self, data, reason=""):
        self.data = data
        self.reason = reason


def format_lines(verdicts):
    """The lines of a recording of verdicts, a dict from each file to its
    Formatted."""
    lines = []
    for file in sorted(verdicts):
        said, detail = verdicts[file].data
        if said == "ok":
            lines.append(f"@{verdicts[file].reason} {file} ok {detail}")
        else:
            lines.append(f"@{verdicts[file].reason} {file} error")
            lines += detail
    return lines


def read_formats(tree):
    verdicts = {}
    current = None
    for line in read(tree):
        if line.startswith("@"):
            reason, file, said, rest = HEADING.match(line).groups()
            current = Formatted((said, rest if said == "ok" else []), reason)
            verdicts[file] = current
        else:
            current.data[1].append(line)
    return verdicts


def path(tree):
    return os.path.join(DIRECTORY, tree + ".txt")


def read(tree):
    with open(path(tree), encoding="utf-8", newline="\n") as handle:
        return handle.read().splitlines()


def write(tree, lines):
    with open(path(tree), "w", encoding="utf-8", newline="\n") as handle:
        handle.write("".join(line + "\n" for line in lines))


def reasons():
    """The reasons of reasons.txt, in order."""
    with open(REASONS, encoding="utf-8") as handle:
        return [line.split(":", 1)[0] for line in handle if line.strip()]


def unexplained(tree, verdicts):
    """The failures for reasons a recording names that reasons.txt does not
    explain."""
    known = set(reasons())
    return [f"{tree}: {unit} names the reason '{verdict.reason}', which {os.path.relpath(REASONS, ROOT)} does "
            "not explain" for unit, verdict in verdicts.items() if verdict.reason and verdict.reason not in known]


def summary(verdicts):
    """How many verdicts are C's, and how many are not, by reason."""
    counts = {}
    for verdict in verdicts:
        counts[verdict.reason] = counts.get(verdict.reason, 0) + 1
    said = [f"{counts.pop('', 0)} recorded from C"]
    return ", ".join(said + [f"{count} amended ({reason})" for reason, count in sorted(counts.items())])


def missing(units, verdicts, tree):
    """The failures for units without a recorded verdict and recorded units
    that are gone."""
    failures = [f"{tree}: {unit} has no recorded verdict" for unit in units if unit not in verdicts]
    return failures + [f"{tree}: {unit} is recorded but no longer exists"
                       for unit in sorted(set(verdicts) - set(units))]


def difference(expected, found):
    """The lines of two verdicts that differ, as a recording writes them."""
    compared = difflib.unified_diff(expected, found, "recorded", "the compiler", lineterm="", n=0)
    lines = [line for line in compared if not line.startswith(("---", "+++", "@@"))]
    return "\n".join("  " + line for line in lines[:40] + (["..."] if len(lines) > 40 else []))
