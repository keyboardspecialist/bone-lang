#!/usr/bin/env python3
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

    compiler_ir.py --bone build/bone --module build/bootstrap/b.wasm [--jobs N]

compares the IR of every file and package of the corpus that the C
compiler lowers. Unlike compiler_checks.py it runs the C compiler: the IR
is not recorded (docs/design/retire-c-front-end.md, stage 1), and the
comparison goes with `bone inspect --ir` in stage 6.
"""

import argparse
import os
import subprocess
import sys
import time

import bone_runs
import compiler_checks

PRELUDE_UNIT = "tests/programs/arith_add"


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


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--bone", required=True)
    parser.add_argument("--module", required=True, help="compiler/ built as a module")
    bone_runs.add_jobs(parser)
    options = parser.parse_args()
    bone = os.path.abspath(options.bone)
    program = bone_runs.Program(bone, os.path.abspath(options.module))
    started = time.monotonic()
    root = compiler_checks.ROOT
    failures = []
    built = alike = 0
    running = 0.0
    with bone_runs.pool(options.jobs) as pool:
        kinds = [(kind, found, [pool.submit(compiler_checks.in_bone, program, root, "--ir", batch)
                                for batch in bone_runs.batches(root, found)])
                 for kind, found in compiler_checks.units(root)]
        whole = (pool.submit(compiler_checks.in_bone, program, root, "--ir-all", [PRELUDE_UNIT]),
                 pool.submit(in_c, bone, root, PRELUDE_UNIT, "--ir-all"))
        checks = [{unit: pool.submit(in_c, bone, root, unit) for unit in found} for _, found, _ in kinds]
        for (kind, found, runs), c_runs in zip(kinds, checks):
            results = {}
            for future in runs:
                sections, elapsed = future.result()
                running += elapsed
                results.update(sections)
            c = {unit: {"ir": future.result()} for unit, future in c_runs.items()}
            more, counts = compare("corpus", kind, found, results, c)
            failures += more
            built += counts["built"]
            alike += counts["alike"]
        sections, elapsed = whole[0].result()
        running += elapsed
        expected = whole[1].result()
    got = in_bone(sections.get(PRELUDE_UNIT))
    if expected is None or got != expected:
        failures.append(f"{PRELUDE_UNIT} with the prelude: "
                        + ("the C compiler built no IR" if expected is None else
                           "the Bone compiler built no IR" if got is None else first_difference(expected, got)))
    print(f"total: alike {alike}/{built}, "
          f"with the prelude {'alike' if expected is not None and got == expected else 'different'}")
    print(f"{running:.2f} s in compiler runs, {time.monotonic() - started:.2f} s in all")
    for failure in failures:
        print(failure, file=sys.stderr)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
