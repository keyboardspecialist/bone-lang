#!/usr/bin/env python3
"""Amends the recorded verdicts (recorded.py) where the compiler no longer
says what they do.

    tests/amend_verdicts.py --bone build/bone --reason NAME [--jobs N] [UNIT...]

NAME must be explained in tests/verdicts/reasons.txt first: write its line
there by hand, saying what the specification says that makes the new verdicts
right, or that a program was added or changed (the reason `corpus`). Then
this replaces the verdict of every unit whose verdict the compiler `bone`
embeds does not give, or only of the units named, marks each with NAME, adds
the units that have no verdict and drops the recorded ones that are gone. It
prints what it changed. A verdict it writes is the compiler's own, so it says
nothing until someone has read it: review the change to tests/verdicts/ line by
line, against the specification, before committing it.

No test and no build runs this. compiler_checks and compiler_front_end fail
on a difference and write nothing.
"""

import argparse
import os
import sys
import tempfile

import bone_runs
import compiler_checks
import compiler_front_end
import corpus
import recorded


def amended(tree, units, expected, found, reason, chosen):
    """expected with the verdicts of found where they differ; prints the
    counts."""
    kept = {}
    changed = added = 0
    for unit in units:
        if unit in expected and (found[unit].data == expected[unit].data or (chosen and unit not in chosen)):
            kept[unit] = expected[unit]
        elif unit in expected or not chosen or unit in chosen:
            changed += unit in expected
            added += unit not in expected
            kept[unit] = found[unit]
            kept[unit].reason = reason
    gone = sorted(set(expected) - set(units))
    if changed or added or gone:
        print(f"{tree}: {changed} changed, {added} added, {len(gone)} gone; {recorded.summary(kept.values())}")
    return kept, bool(changed or added or gone)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    parser.add_argument("--bone", required=True)
    parser.add_argument("--module", help="compiler/ built as a module (default: bootstrap/b.wasm beside bone)")
    parser.add_argument("--reason", required=True, help="a name tests/verdicts/reasons.txt explains")
    bone_runs.add_jobs(parser)
    parser.add_argument("units", nargs="*", help="the units to amend (default: every one that differs)")
    options = parser.parse_args()
    if options.reason not in recorded.reasons():
        raise SystemExit(f"{os.path.relpath(recorded.REASONS, recorded.ROOT)} does not explain '{options.reason}': "
                         "write its line there first")
    bone = os.path.abspath(options.bone)
    module = options.module or os.path.join(os.path.dirname(bone), "bootstrap", "b.wasm")
    program = bone_runs.Program(bone, os.path.abspath(module))
    chosen = set(options.units)
    any_changed = False
    with bone_runs.pool(options.jobs) as pool:
        for label, change in corpus.TREES:
            with corpus.tree(label, change) as root:
                units = compiler_checks.recorded_units(root)
                found = compiler_checks.gathered(compiler_checks.submit(pool, program, root, units))
            tree = compiler_checks.recording(label)
            kept, changed = amended(tree, units, recorded.read_checks(tree), found, options.reason, chosen)
            if changed:
                recorded.write(tree, recorded.check_lines(kept))
            any_changed = any_changed or changed
        paths = compiler_front_end.recorded_files()
        with tempfile.TemporaryDirectory() as directory:
            altered = list(corpus.cut_copies(directory, paths))
            for tree, below, names in (("format-corpus", corpus.ROOT, paths), ("format-altered", directory, altered)):
                found = compiler_front_end.gathered(compiler_front_end.submit(pool, program, below, names))
                kept, changed = amended(tree, names, recorded.read_formats(tree), found, options.reason, chosen)
                if changed:
                    recorded.write(tree, recorded.format_lines(kept))
                any_changed = any_changed or changed
    print("review the change to tests/verdicts/" if any_changed else "every verdict is as recorded")
    return 0


if __name__ == "__main__":
    sys.exit(main())
