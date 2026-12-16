"""The IR the Bone compiler in compiler/ builds against the C compiler's.

Both print the IR in the canonical text of `bone inspect --ir` (see
src/ir_text.c): `compiler --ir` for a unit the compiler accepts, and the C
compiler's hidden `bone inspect --ir`. The text names what it lists by
name and position instead of by internal number, so the two agree when
they lower the same program the same way, whatever order they build their
tables in. A record is a line at column 0 and the indented lines after it;
the records of a unit are compared as a sorted list, since only their
order may differ. `--ir` leaves out the prelude's records, which are the
same for every unit; one unit is compared with `--ir-all`, which keeps them.
"""

import subprocess


def records(text):
    """The records of an IR listing, sorted: each a line at column 0 and the
    indented lines after it."""
    found = []
    for line in text.split("\n"):
        if not line:
            continue
        if line.startswith(" ") and found:
            found[-1] += "\n" + line
        else:
            found.append(line)
    return sorted(found)


def in_c(bone, root, unit, option="--ir"):
    """The records of the C compiler's IR of unit below root, or None when
    it does not build one."""
    done = subprocess.run([bone, "inspect", option, unit], capture_output=True, cwd=root)
    if done.returncode != 0:
        return None
    return records(done.stdout.decode())


def in_bone(sections, verdict="ir"):
    """The records of the Bone compiler's IR in a unit's sections, or None."""
    if sections is None or verdict not in sections:
        return None
    return records("\n".join(sections[verdict]))


def first_difference(expected, got):
    """The first record one side has and the other does not, for a report."""
    missing = sorted(set(expected) - set(got))
    extra = sorted(set(got) - set(expected))
    shown = []
    if missing:
        shown.append("C only:\n" + missing[0])
    if extra:
        shown.append("Bone only:\n" + extra[0])
    if not shown:
        shown.append("the same records, counted differently")
    return f"{len(missing)} C only, {len(extra)} Bone only; " + "\n".join(shown)


def compare(label, kind, units, bone, c):
    """Compares the IR of units, the files or the packages of a tree: bone
    maps each unit to the sections the Bone compiler printed, c each to what
    the C compiler made of it, whose "ir" is its records or None. Prints the
    counts; returns the failures and the counts."""
    failures = []
    built = 0
    alike = 0
    for unit in units:
        expected = c[unit].get("ir")
        got = in_bone(bone.get(unit))
        if expected is None:
            if got is not None:
                failures.append(f"{label} {kind} {unit}: the Bone compiler built an IR the C compiler did not")
            continue
        built += 1
        if got is None:
            failures.append(f"{label} {kind} {unit}: the Bone compiler built no IR")
        elif got != expected:
            failures.append(f"{label} {kind} {unit}: {first_difference(expected, got)}")
        else:
            alike += 1
    print(f"{label} {kind}: IR alike {alike}/{built}")
    return failures, {"built": built, "alike": alike}
