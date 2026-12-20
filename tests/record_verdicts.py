#!/usr/bin/env python3
"""Records the C front end's verdicts on the corpus and its altered copies
in tests/verdicts/ (recorded.py says the format), which compiler_checks.py
and compiler_front_end.py hold the compiler of compiler/ to.

    tests/record_verdicts.py --bone build/bone [--jobs N] [--check]

Run it while the C front end exists, whenever the front ends' messages
change or files are added to the corpus, the examples or compiler/, and
review the change to tests/verdicts/ like any other expected output. It
runs `bone inspect --diagnostics`, which prints what the C front end's
`bone check --diagnostic-format=json` printed, on every unit of each tree of
compiler_checks.py and `bone inspect --format`, which prints what the C
formatter's `bone fmt --stdout` printed, on every file and altered copy of
compiler_front_end.py, and rewrites every recording; with --check, the
`recorded_verdicts` test, it writes nothing and fails when a recording is
not what the C front end says now.
"""

import argparse
import os
import subprocess
import sys
import tempfile

import bone_runs
import compiler_checks
import compiler_front_end
import recorded


def check(bone, root, unit):
    done = subprocess.run([bone, "inspect", "--diagnostics", unit], cwd=root, capture_output=True)
    return recorded.from_check(done.stdout)


def formats(pool, bone, directory, paths):
    futures = {path: pool.submit(compiler_front_end.in_c, bone, directory, path) for path in paths}
    return {path: future.result() for path, future in futures.items()}


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    parser.add_argument("--bone", required=True, help="a bone with the C front end")
    parser.add_argument("--check", action="store_true", help="fail on a stale recording, writing nothing")
    bone_runs.add_jobs(parser)
    options = parser.parse_args()
    bone = os.path.abspath(options.bone)
    written = []
    stale = []

    def store(tree, lines):
        if options.check:
            if not recorded.current(tree, lines):
                stale.append(tree)
        else:
            recorded.write(tree, lines)
        written.append(tree)

    with bone_runs.pool(options.jobs) as pool:
        for label, change, _, _ in compiler_checks.TREES:
            with compiler_checks.tree(label, change) as root:
                units = [unit for _, found in compiler_checks.units(root) for unit in found]
                futures = {unit: pool.submit(check, bone, root, unit) for unit in units}
                verdicts = {unit: future.result() for unit, future in futures.items()}
                lines = recorded.check_lines(verdicts)
                again = recorded.parse_checks(lines)
                for unit, verdict in verdicts.items():
                    if again[unit].data != verdict.data:
                        raise SystemExit(f"{label}: {unit} does not read back as it was written")
                store(compiler_checks.recording(label), lines)
        paths = compiler_front_end.corpus()
        store("format-corpus", recorded.format_lines(formats(pool, bone, recorded.ROOT, paths)))
        with tempfile.TemporaryDirectory() as directory:
            altered = compiler_front_end.variants(directory, paths)
            store("format-altered", recorded.format_lines(formats(pool, bone, directory, altered)))
    if options.check:
        for tree in stale:
            print(f"{os.path.relpath(recorded.path(tree), recorded.ROOT)} is not what the C front end says: "
                  "run tests/record_verdicts.py and review the change", file=sys.stderr)
        print(f"{len(written) - len(stale)}/{len(written)} recordings current")
        return 1 if stale else 0
    total = 0
    for tree in written:
        size = os.path.getsize(recorded.path(tree))
        total += size
        print(f"{os.path.relpath(recorded.path(tree), recorded.ROOT)}: {size} bytes")
    print(f"{total} bytes in all")
    return 0


if __name__ == "__main__":
    sys.exit(main())
