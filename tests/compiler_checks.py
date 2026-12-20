#!/usr/bin/env python3
"""Checks the front end in compiler/ against the C compiler's recorded
verdicts.

    compiler_checks.py --bone build/bone --module build/compiler.wasm [--jobs N]

Every Bone file of the program corpus, the examples, the prelude and
compiler/ itself, each on its own as `bone check FILE` takes it, and every
directory of the corpus and the examples that holds Bone files or a
manifest, and compiler/, as `bone check DIRECTORY` takes it, goes through
the compiler in compiler/, in these trees, and what it reports is compared
with what `bone check` reported, as record_verdicts.py recorded it in
tests/verdicts/checks-TREE.txt (recorded.py):

    corpus      the files as they are: loading, resolver, type checker,
                boundary check, effect checker, contract checks and the
                checks of IR lowering (compiler_ir.py compares the IR
                itself with the C compiler's, live)
    unimported  each file without its first `use` line: resolver, type
                checker and boundary check
    doubled     each file with its last declaration written twice: resolver
    retyped     each file with its first Int64 written Bool: type checker
                and boundary check, as in the trees below
    quoted      each file with its first `true` a text
    armless     each file without the last arm of its first one-line match

compiler_resolver.py says what the resolver's comparison requires and
compiler_typecheck.py the others'; their lines and failures are prefixed
`resolver:`, `types:`, `boundaries:`, `effects:`, `contracts:` and
`ownership:`. A unit without a recorded verdict, or a recorded unit that is
gone, fails. The compiler runs from --module, compiler/ built as a module
(B, the compiler `bone` embeds; never in the interpreter, which takes
minutes a run); with many units to each run and the runs in parallel.
"""

import argparse
import contextlib
import os
import sys
import tempfile
import time

import bone_runs
import compiler_resolver as resolver
import compiler_typecheck as typecheck
import recorded

ROOT = resolver.ROOT

# Each tree: its label, how its files are altered, the compiler's options
# for its units, and the comparisons made on it. The compiler prints the
# resolver's verdict before the type checker's, so a `--types` run serves
# both.
TREES = [
    ("corpus", None, ["--ownership"], ("resolver", "types", "boundaries", "effects", "contracts", "ownership")),
    ("unimported", resolver.without_import, ["--types"], ("resolver", "types", "boundaries")),
    ("doubled", resolver.doubled, ["--resolve"], ("resolver",)),
    ("retyped", typecheck.retyped, ["--types"], ("types", "boundaries")),
    ("quoted", typecheck.quoted, ["--types"], ("types", "boundaries")),
    ("armless", typecheck.without_last_arm, ["--types"], ("types", "boundaries")),
]


def recording(label):
    """The name of the recording of a tree."""
    return "checks-" + label


@contextlib.contextmanager
def tree(label, change):
    """The root of a tree: the repository, or a temporary copy altered by
    change."""
    if change is None:
        yield ROOT
        return
    with tempfile.TemporaryDirectory(prefix="bone-" + label + "-") as root:
        resolver.altered(root, change)
        yield root


def units(root):
    """The files and the packages of a tree."""
    return [("files", resolver.files(root)), ("packages", resolver.packages(root))]


def sections(output):
    """What the compiler printed for each unit: its sections by verdict,
    each the lines it lists (the message for `load`)."""
    lines = output.decode().split("\n")
    found = {}
    at = 0
    while at < len(lines) and lines[at]:
        _, unit, verdict, *rest = lines[at].split(" ", 3)
        at += 1
        entry = found.setdefault(unit, {})
        if verdict == "load":
            entry["load"] = rest[0] if rest else ""
            continue
        count = int(rest[0])
        entry.setdefault(verdict, lines[at:at + count])
        at += count
    return found


def in_bone(program, root, option, units):
    """The sections the compiler prints for units below root, and the time
    the run takes."""
    start = time.monotonic()
    # The compiler takes a directory to write modules to, which checking
    # leaves empty.
    with tempfile.TemporaryDirectory(prefix="bone-compiler-out-") as out:
        output = program.run(["--dir=source=" + root, "--dir=prelude=" + os.path.join(ROOT, "src"),
                              "--dir=out=" + out], [option] + units)
    return sections(output), time.monotonic() - start


def expected(verdict):
    """What each comparison needs of the C compiler's recorded verdict on a
    unit."""
    return {"resolver": resolver.in_c(verdict),
            "types": typecheck.in_c(verdict),
            "boundaries": typecheck.boundaries_in_c(verdict),
            "effects": typecheck.effects_in_c(verdict),
            "contracts": typecheck.contracts_in_c(verdict),
            "ownership": typecheck.ownership_in_c(verdict)}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--bone", required=True)
    parser.add_argument("--module", required=True, help="compiler/ built as a module")
    bone_runs.add_jobs(parser)
    options = parser.parse_args()
    bone = os.path.abspath(options.bone)
    program = bone_runs.Program(bone, os.path.abspath(options.module))
    started = time.monotonic()

    failures = []
    totals = {}
    running = 0.0
    with contextlib.ExitStack() as stack, bone_runs.pool(options.jobs) as pool:
        work = []
        for label, change, tree_options, comparisons in TREES:
            root = stack.enter_context(tree(label, change))
            verdicts = recorded.read_checks(recording(label))
            kinds = units(root)
            failures += recorded.missing([unit for _, found in kinds for unit in found], verdicts, label)
            runs = [[pool.submit(in_bone, program, root, option, batch)
                     for option in tree_options for batch in bone_runs.batches(root, found)]
                    for _, found in kinds]
            work.append((label, comparisons, kinds, runs, verdicts))
        for label, comparisons, kinds, runs, verdicts in work:
            for (kind, found), kind_runs in zip(kinds, runs):
                bone_results = {}
                for future in kind_runs:
                    sections_found, elapsed = future.result()
                    running += elapsed
                    for unit, entry in sections_found.items():
                        merged = bone_results.setdefault(unit, {})
                        for verdict, lines in entry.items():
                            merged.setdefault(verdict, lines)
                present = [unit for unit in found if unit in verdicts]
                c = {unit: expected(verdicts[unit]) for unit in present}
                if "resolver" in comparisons:
                    print("resolver: ", end="")
                    failures += ["resolver: " + failure for failure in
                                 resolver.compare(label, kind, present, bone_results, c)]
                for name, compare in (("types", typecheck.compare), ("boundaries", typecheck.compare_boundaries),
                                      ("effects", typecheck.compare_effects),
                                      ("contracts", typecheck.compare_contracts),
                                      ("ownership", typecheck.compare_ownership)):
                    if name in comparisons:
                        print(name + ": ", end="")
                        more, counts = compare(label, kind, present, bone_results, c)
                        failures += [name + ": " + failure for failure in more]
                        if name == "types":
                            for key, value in counts.items():
                                totals[key] = totals.get(key, 0) + value
    print(f"types: total: (a) {totals.get('accepted alike', 0)}/{totals.get('accepted', 0)}, "
          f"(b) {totals.get('in scope alike', 0)}/{totals.get('in scope', 0)}, (c) {totals.get('out of scope', 0)}")
    print(f"{running:.2f} s in compiler runs, {time.monotonic() - started:.2f} s in all")
    for failure in failures:
        print(failure, file=sys.stderr)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
