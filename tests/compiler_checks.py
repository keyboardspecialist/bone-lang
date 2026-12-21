#!/usr/bin/env python3
"""Checks the diagnostics of the compiler in compiler/ against the recorded
verdicts.

    compiler_checks.py --bone build/bone --module build/bootstrap/b.wasm [--jobs N]

Every unit of every tree of corpus.py but those of compiler/ goes through
the compiler's `--check`, as `bone check --diagnostic-format=json` does, and
what it reports must be the unit's verdict in tests/verdicts/checks-TREE.txt
(recorded.py): the same load error, or the same errors in the same order, in
file, line, column, code and message, with their secondary locations. A
unit without a recorded verdict, or a recorded unit that is gone, fails.

The units of compiler/ have no recorded verdict, since every change to the
compiler changes them; seed_diagnostics.py compares what the seed says of
them.

The compiler runs from --module, compiler/ built as a module (B, the
compiler `bone` embeds), with many units to each run and the runs in
parallel.
"""

import argparse
import os
import sys
import tempfile
import time

import bone_runs
import corpus
import recorded


def recording(label):
    """The name of the recording of a tree."""
    return "checks-" + label


def verdicts(program, root, units):
    """The compiler's verdict on each of units below root."""
    # The compiler takes a directory to write modules to, which checking
    # leaves empty.
    with tempfile.TemporaryDirectory(prefix="bone-compiler-out-") as out:
        output = program.run(["--dir=source=" + root,
                              "--dir=prelude=" + os.path.dirname(os.path.join(corpus.ROOT, corpus.PRELUDE)),
                              "--dir=out=" + out], ["--check", "--json"] + units)
    lines = output.decode().split("\n")
    found = {}
    at = 0
    while at < len(lines) and lines[at]:
        # `@@ UNIT load 1` and the message, or `@@ UNIT checked|errors 1` and
        # the JSON of the diagnostics (compiler/report.bone).
        _, unit, kind, count = lines[at].split(" ", 3)
        if int(count) != 1:
            raise RuntimeError(f"{unit}: {lines[at]}")
        body = lines[at + 1]
        found[unit] = recorded.Verdict({"message": body}) if kind == "load" else recorded.from_json(body)
        at += 2
    return found


def submit(pool, program, root, units):
    """Starts the runs that give the verdicts on units below root."""
    return [pool.submit(verdicts, program, root, batch) for batch in bone_runs.batches(root, units)]


def gathered(runs):
    """The verdicts of the runs submit started."""
    found = {}
    for run in runs:
        found.update(run.result())
    return found


def recorded_units(root):
    return [unit for unit in corpus.units(root) if not corpus.of_the_compiler(unit)]


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    parser.add_argument("--bone", required=True)
    parser.add_argument("--module", required=True, help="compiler/ built as a module")
    bone_runs.add_jobs(parser)
    options = parser.parse_args()
    program = bone_runs.Program(os.path.abspath(options.bone), os.path.abspath(options.module))
    started = time.monotonic()
    failures = []
    with bone_runs.pool(options.jobs) as pool:
        for label, change in corpus.TREES:
            with corpus.tree(label, change) as root:
                units = recorded_units(root)
                found = gathered(submit(pool, program, root, units))
            expected = recorded.read_checks(recording(label))
            failures += recorded.missing(units, expected, label) + recorded.unexplained(label, expected)
            alike = 0
            for unit in units:
                if unit not in expected:
                    continue
                if unit in found and found[unit].data == expected[unit].data:
                    alike += 1
                else:
                    failures.append(f"{label} {unit}:\n" + recorded.difference(
                        recorded.said(unit, expected[unit]), recorded.said(unit, found.get(unit))))
            print(f"{label}: {alike}/{len(units)} units as recorded, {recorded.summary(expected.values())}")
    print(f"{time.monotonic() - started:.2f} s in all")
    for failure in failures:
        print(failure, file=sys.stderr)
    if failures:
        print(recorded.ADVICE, file=sys.stderr)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
