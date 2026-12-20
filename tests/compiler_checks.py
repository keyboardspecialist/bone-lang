#!/usr/bin/env python3
"""Checks the resolver and the type checker in compiler/ against the C
compiler.

    compiler_checks.py --bone build/bone [--module build/compiler.wasm] [--jobs N]

Every Bone file of the program corpus, the examples, the prelude and
compiler/ itself, each on its own as `bone check FILE` takes it, and every
directory of the corpus and the examples that holds Bone files or a
manifest, and compiler/, as `bone check DIRECTORY` takes it, goes through
the compiler in compiler/ and through `bone check`, in these trees:

    corpus      the files as they are: resolver, type checker, boundary
                check, effect checker, contract checks and the checks of
                IR lowering, with the references, types and effect rows
                of every package `bone check` accepts against those
                `bone inspect` lists
    unimported  each file without its first `use` line: resolver, type
                checker and boundary check
    doubled     each file with its last declaration written twice: resolver
    retyped     each file with its first Int64 written Bool: type checker
                and boundary check, as in the trees below
    quoted      each file with its first `true` a text
    armless     each file without the last arm of its first one-line match

compiler_resolver.py says what the resolver's comparison requires, and
compiler_typecheck.py the type checker's, compiler_ir.py the IR's and
compiler_description.py the program description's; their lines and
failures are prefixed `resolver:`, `types:`, `boundaries:`, `effects:`,
`contracts:`, `ownership:`, `ir:` and `description:`. The descriptions are compared,
on the corpus tree, only with --module, which needs the C compiler's
WebAssembly back end: each unit `bone build` builds against the Bone
compiler's encoding. The compiler runs from --module, a module `bone build` made
of compiler/, else in the interpreter; with many units to each run and the
runs and `bone check` in parallel.
"""

import argparse
import collections
import contextlib
import json
import os
import subprocess
import sys
import tempfile
import time

import bone_runs
import compiler_description as description
import compiler_ir as ir
import compiler_resolver as resolver
import compiler_typecheck as typecheck

ROOT = resolver.ROOT
# The unit whose IR is compared with the prelude's records too.
PRELUDE_UNIT = "tests/programs/arith_add"

# Each tree: its label, how its files are altered, the compiler's options
# for its files and its packages, and the comparisons made on it. The
# compiler prints the resolver's verdict before the type checker's, so a
# `--types` run serves both.
TREES = [
    ("corpus", None, ["--ownership", "--ir"], ["--references", "--typed", "--ownership", "--ir"],
     ("resolver", "types", "boundaries", "effects", "contracts", "ownership", "ir")),
    ("unimported", resolver.without_import, ["--types"], ["--types"], ("resolver", "types", "boundaries")),
    ("doubled", resolver.doubled, ["--resolve"], ["--resolve"], ("resolver",)),
    ("retyped", typecheck.retyped, ["--types"], ["--types"], ("types", "boundaries")),
    ("quoted", typecheck.quoted, ["--types"], ["--types"], ("types", "boundaries")),
    ("armless", typecheck.without_last_arm, ["--types"], ["--types"], ("types", "boundaries")),
]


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


def in_c(bone, root, unit, listing, lowered, described):
    """What the C compiler makes of unit below root, reduced to what the
    comparisons need: for the resolver, for the type checker, with listing,
    when it checks the unit without errors, the references and types `bone
    inspect` lists, with lowered its IR (see compiler_ir.py), and with
    described the description of the module `bone build` makes of it (see
    compiler_description.py)."""
    done = subprocess.run([bone, "check", "--diagnostic-format=json", unit], capture_output=True, cwd=root)
    result = {"resolver": resolver.in_c(done.stdout, done.returncode),
              "types": typecheck.in_c(done.stdout, done.returncode),
              "boundaries": typecheck.boundaries_in_c(done.stdout),
              "effects": typecheck.effects_in_c(done.stdout),
              "contracts": typecheck.contracts_in_c(done.stdout),
              "ownership": typecheck.ownership_in_c(done.stdout)}
    if listing and done.returncode == 0:
        artifacts = json.loads(bone_runs.run([bone, "inspect", unit], cwd=root))["artifacts"]
        result["references"] = resolver.inspected(artifacts)
        result["typed"] = typecheck.inspected(artifacts)
        result["rows"] = typecheck.effect_rows(artifacts)
    if lowered and done.returncode == 0:
        result["ir"] = ir.in_c(bone, root, unit)
    if described and done.returncode == 0:
        result["description"] = description.in_c(bone, root, unit)
    return result


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--bone", required=True)
    parser.add_argument("--module", help="compiler/ built with `bone build`")
    bone_runs.add_jobs(parser)
    options = parser.parse_args()
    bone = os.path.abspath(options.bone)
    program = bone_runs.Program(bone, os.path.abspath(options.module) if options.module else resolver.PACKAGE)
    print("wasm module" if options.module else "interpreter")
    started = time.monotonic()

    trees = TREES
    if options.module:
        # `--description` prints the IR and then the description.
        trees = [(label, change, [option if option != "--ir" else "--description" for option in file_options],
                  [option if option != "--ir" else "--description" for option in package_options],
                  comparisons + (("description",) if "ir" in comparisons else ()))
                 for label, change, file_options, package_options, comparisons in TREES]

    with contextlib.ExitStack() as stack, bone_runs.pool(options.jobs) as pool:
        work = []
        for label, change, file_options, package_options, comparisons in trees:
            root = ROOT
            if change is not None:
                root = stack.enter_context(tempfile.TemporaryDirectory(prefix="bone-" + label + "-"))
                resolver.altered(root, change)
            kinds = [("files", resolver.files(root), file_options, False),
                     ("packages", resolver.packages(root), package_options, label == "corpus")]
            runs = [[pool.submit(in_bone, program, root, option, batch)
                     for option in kind_options for batch in bone_runs.batches(root, units)]
                    for _, units, kind_options, _ in kinds]
            work.append([label, comparisons, root, kinds, runs])
        # The compiler's runs are the longest, so they go first.
        for item in work:
            item.append([{unit: pool.submit(in_c, bone, item[2], unit, listing, "ir" in item[1],
                                              "description" in item[1]) for unit in units}
                         for _, units, _, listing in item[3]])
        # The prelude's records, which `--ir` leaves out, on one unit.
        whole = (pool.submit(in_bone, program, ROOT, "--ir-all", [PRELUDE_UNIT]),
                 pool.submit(ir.in_c, bone, ROOT, PRELUDE_UNIT, "--ir-all"))

        failures = []
        totals = collections.Counter()
        lowered = collections.Counter()
        described = collections.Counter()
        running = 0.0
        for label, comparisons, _, kinds, runs, checks in work:
            for (kind, units, _, listing), kind_runs, kind_checks in zip(kinds, runs, checks):
                bone_results = {}
                for future in kind_runs:
                    found, elapsed = future.result()
                    running += elapsed
                    for unit, entry in found.items():
                        merged = bone_results.setdefault(unit, {})
                        for verdict, lines in entry.items():
                            merged.setdefault(verdict, lines)
                c = {unit: future.result() for unit, future in kind_checks.items()}
                if "resolver" in comparisons:
                    print("resolver: ", end="")
                    failures += ["resolver: " + failure for failure in
                                 resolver.compare(label, kind, units, bone_results, c, listing)]
                if "types" in comparisons:
                    print("types: ", end="")
                    more, counts = typecheck.compare(label, kind, units, bone_results, c, listing)
                    failures += ["types: " + failure for failure in more]
                    totals.update(counts)
                if "boundaries" in comparisons:
                    print("boundaries: ", end="")
                    more, _ = typecheck.compare_boundaries(label, kind, units, bone_results, c)
                    failures += ["boundaries: " + failure for failure in more]
                if "effects" in comparisons:
                    print("effects: ", end="")
                    more, counts = typecheck.compare_effects(label, kind, units, bone_results, c, listing)
                    failures += ["effects: " + failure for failure in more]
                if "contracts" in comparisons:
                    print("contracts: ", end="")
                    more, counts = typecheck.compare_contracts(label, kind, units, bone_results, c)
                    failures += ["contracts: " + failure for failure in more]
                if "ownership" in comparisons:
                    print("ownership: ", end="")
                    more, _ = typecheck.compare_ownership(label, kind, units, bone_results, c)
                    failures += ["ownership: " + failure for failure in more]
                if "ir" in comparisons:
                    print("ir: ", end="")
                    more, counts = ir.compare(label, kind, units, bone_results, c)
                    failures += ["ir: " + failure for failure in more]
                    lowered.update(counts)
                if "description" in comparisons:
                    print("description: ", end="")
                    more, counts = description.compare(label, kind, units, bone_results, c)
                    failures += ["description: " + failure for failure in more]
                    described.update(counts)
            kinds.clear()
            runs.clear()
            checks.clear()

    found, elapsed = whole[0].result()
    running += elapsed
    expected = whole[1].result()
    got = ir.in_bone(found.get(PRELUDE_UNIT))
    if expected is None or got != expected:
        failures.append(f"ir: {PRELUDE_UNIT} with the prelude: "
                        + ("the C compiler built no IR" if expected is None else
                           "the Bone compiler built no IR" if got is None else ir.first_difference(expected, got)))
    print(f"ir: total: alike {lowered['alike']}/{lowered['built']}, "
          f"with the prelude {'alike' if expected is not None and got == expected else 'different'}")
    if options.module:
        print(f"description: total: alike {described['alike']}/{described['built']}")
    print(f"types: total: (a) {totals['accepted alike']}/{totals['accepted']}, (b) {totals['in scope alike']}/"
          f"{totals['in scope']}, (c) {totals['out of scope']}, types {totals['typed alike']}/{totals['typed']}")
    print(f"{running:.2f} s in compiler runs, {time.monotonic() - started:.2f} s in all")
    for failure in failures:
        print(failure, file=sys.stderr)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
