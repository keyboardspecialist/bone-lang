"""The C front end's verdicts on the corpus and its altered copies, recorded
as expected outputs (docs/design/retire-c-front-end.md, stage 1), so that
compiler_front_end.py and compiler_checks.py hold the compiler of compiler/
to what C said without running it. record_verdicts.py writes them.

tests/verdicts/<tree>.txt holds one tree, its units in order. What `bone
check --diagnostic-format=json` makes of a unit (compiler_checks.py):

    @ UNIT ok                      no errors
    @ UNIT load MESSAGE            the unit does not load
    @ UNIT errors [limited]        the errors that follow, in order; limited
                                   when C stopped at its limit of 256
    [FILE:]LINE:COLUMN: CODE: MESSAGE
      & [FILE:]LINE:COLUMN         a secondary location of the error above

FILE is left out for the unit itself and is relative to the unit's
directory otherwise (a package's directory, a file's parent), so that most
lines name no file; `<prelude>` is the prelude.

What `bone fmt --stdout` makes of a file (compiler_front_end.py, the trees
named format-*):

    @ FILE ok DIGEST               formatted; the first 16 hexadecimal
                                   digits of the SHA-256 of what it prints
    @ FILE error                   rejected, with the errors that follow
    LINE:COLUMN: error[CODE]: MESSAGE
"""

import hashlib
import json
import os
import posixpath
import re

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DIRECTORY = os.path.join(ROOT, "tests", "verdicts")
ERROR = re.compile(r"^(?:(.+?):)?(\d+):(\d+): (BONE-[A-Z0-9-]+): (.*)$")
SECONDARY = re.compile(r"^  & (?:(.+?):)?(\d+):(\d+)$")
REGENERATE = "run tests/record_verdicts.py while the C front end exists"


def path(tree):
    return os.path.join(DIRECTORY, tree + ".txt")


def digest(formatted):
    return hashlib.sha256(formatted).hexdigest()[:16]


class Verdict:
    """What C made of a unit: data, the diagnostics of `bone check
    --diagnostic-format=json` reduced to their errors (a list of objects in
    its schema), or the object of a load error; and whether it stopped at
    its limit of diagnostics."""

    def __init__(self, data, limited=False):
        self.data = data
        self.limited = limited


def location(file, line, column, role=None):
    found = {"file": file, "start": {"line": int(line), "column": int(column)}}
    if role is not None:
        found["role"] = role
    return found


def from_check(output):
    """The verdict in the output of `bone check --diagnostic-format=json`."""
    lines = output.decode().splitlines()
    data = json.loads(lines[0])
    if isinstance(data, dict):
        return Verdict({"message": data["message"]})
    limited = len(lines) > 1 and "diagnostic limit exceeded" in lines[1]
    errors = []
    for diagnostic in data:
        if diagnostic["severity"] != "error":
            continue
        if "\n" in diagnostic["message"]:
            raise ValueError("a message of more than one line: " + diagnostic["message"])
        places = diagnostic["locations"]
        first = places[0]
        kept = [location(first["file"], first["start"]["line"], first["start"]["column"])]
        kept += [location(place["file"], place["start"]["line"], place["start"]["column"], "secondary")
                 for place in places[1:] if place.get("role") == "secondary"]
        errors.append({"severity": "error", "code": diagnostic["code"], "message": diagnostic["message"],
                       "locations": kept})
    return Verdict(errors, limited)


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


def check_lines(verdicts):
    """The lines of a recording of verdicts, a dict from each unit to its
    Verdict."""
    lines = []
    for unit in sorted(verdicts):
        verdict = verdicts[unit]
        if isinstance(verdict.data, dict):
            lines.append(f"@ {unit} load {verdict.data['message']}")
        elif not verdict.data:
            lines.append(f"@ {unit} ok")
        else:
            lines.append(f"@ {unit} errors" + (" limited" if verdict.limited else ""))
            for error in verdict.data:
                first, *rest = error["locations"]
                lines.append(f"{written(unit, first)}: {error['code']}: {error['message']}")
                lines += [f"  & {written(unit, place)}" for place in rest]
    return lines


def read_checks(tree):
    return parse_checks(read(tree))


def parse_checks(lines):
    verdicts = {}
    current = None
    unit = None
    for line in lines:
        if line.startswith("@ "):
            unit, kind, *rest = line[2:].split(" ", 2)
            if kind == "load":
                verdicts[unit] = Verdict({"message": rest[0] if rest else ""})
            else:
                verdicts[unit] = Verdict([], rest == ["limited"])
            current = verdicts[unit]
        elif (secondary := SECONDARY.match(line)) is not None:
            current.data[-1]["locations"].append(placed(unit, *secondary.groups(), "secondary"))
        else:
            file, line_number, column, code, message = ERROR.match(line).groups()
            current.data.append({"severity": "error", "code": code, "message": message,
                                 "locations": [placed(unit, file, line_number, column)]})
    return verdicts


def format_lines(verdicts):
    """The lines of a recording of what `bone fmt` made of each file:
    ("ok", digest) or ("error", errors), each error `LINE:COLUMN:
    error[CODE]: MESSAGE`."""
    lines = []
    for file in sorted(verdicts):
        verdict, detail = verdicts[file]
        if verdict == "ok":
            lines.append(f"@ {file} ok {detail}")
        else:
            lines.append(f"@ {file} error")
            lines += detail
    return lines


def read_formats(tree):
    verdicts = {}
    for line in read(tree):
        if line.startswith("@ "):
            file, verdict, *rest = line[2:].split(" ", 2)
            verdicts[file] = ("ok", rest[0]) if verdict == "ok" else ("error", [])
        else:
            verdicts[file][1].append(line)
    return verdicts


def write(tree, lines):
    os.makedirs(DIRECTORY, exist_ok=True)
    with open(path(tree), "w", encoding="utf-8", newline="\n") as handle:
        handle.write("".join(line + "\n" for line in lines))


def current(tree, lines):
    """Whether the recording of tree holds lines."""
    if not os.path.isfile(path(tree)):
        return False
    with open(path(tree), encoding="utf-8", newline="\n") as handle:
        return handle.read() == "".join(line + "\n" for line in lines)


def read(tree):
    if not os.path.isfile(path(tree)):
        raise SystemExit(f"{path(tree)} is missing: {REGENERATE}")
    with open(path(tree), encoding="utf-8", newline="\n") as handle:
        return handle.read().splitlines()


def missing(units, verdicts, tree):
    """The failures for units without a recorded verdict and recorded units
    that are gone."""
    failures = [f"{tree}: {unit} has no recorded verdict ({REGENERATE})" for unit in units if unit not in verdicts]
    failures += [f"{tree}: {unit} is recorded but no longer exists ({REGENERATE})"
                 for unit in sorted(set(verdicts) - set(units))]
    return failures
