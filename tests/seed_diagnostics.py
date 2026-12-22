#!/usr/bin/env python3
"""Compares what the seed and the current compiler say of compiler/.

    seed_diagnostics.py --bone build/bone --seed build/bone_seed [--jobs N]

The recorded verdicts (recorded.py) hold the compiler to a second opinion on
the corpus, but leave out compiler/, whose files change with every change to
the compiler. For those the seed is the second opinion: `bone_seed` is
`bone` with the seed embedded (seed_differs.py). Every unit of compiler/ and
of what depends on it, in every tree of corpus.py, must get the same output
from `bone check --diagnostic-format=json` of both, and every cut copy of a
file of compiler/ from `bone fmt --stdout`, but for the differences
seed-differs.txt lists, under the tree's name or `format`.
"""

import argparse
import os
import subprocess
import sys
import tempfile
import time

import bone_runs
import corpus
import recorded
import seed_differs


def said(bone, root, command):
    done = subprocess.run([bone] + command, cwd=root, capture_output=True)
    if done.returncode not in (0, 1):
        raise RuntimeError(f"{bone} {' '.join(command)} exited with {done.returncode}: {done.stderr!r}")
    return (done.returncode, done.stdout, done.stderr)


def lines(outcome):
    """An outcome as lines to compare, the JSON of diagnostics one to each."""
    status, output, errors = outcome
    text = (output + errors).decode(errors="replace").replace('},{"schema"', '},\n{"schema"')
    return [f"exit status {status}"] + text.split("\n")


def compare(pool, seed, bone, tree, root, commands):
    """The failures where the two differ on commands, a dict from the name
    of what each is about to its arguments, run in root."""
    started = {name: (pool.submit(said, seed, root, command), pool.submit(said, bone, root, command))
               for name, command in commands.items()}
    differing = {}
    for name, (old, new) in started.items():
        if old.result() != new.result():
            differing[name] = recorded.difference(lines(old.result()), lines(new.result()))
    print(f"{tree}: {len(commands) - len(differing)}/{len(commands)} alike")
    failures = seed_differs.judge(tree, sorted(differing))
    return [failure + "\n" + differing[failure.split(":", 1)[0].split(" ", 1)[1]] for failure in failures]


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    parser.add_argument("--bone", required=True)
    parser.add_argument("--seed", required=True, help="bone with the seed embedded")
    bone_runs.add_jobs(parser)
    options = parser.parse_args()
    bone = os.path.abspath(options.bone)
    seed = os.path.abspath(options.seed)
    started = time.monotonic()
    failures = []
    with bone_runs.pool(options.jobs) as pool:
        for label, change in corpus.TREES:
            with corpus.tree(label, change) as root:
                units = [unit for unit in corpus.units(root) if corpus.of_the_compiler(unit)]
                failures += compare(pool, seed, bone, label, root,
                                    {unit: ["check", "--diagnostic-format=json", unit] for unit in units})
        paths = [path for path in corpus.files() if corpus.of_the_compiler(path)]
        with tempfile.TemporaryDirectory() as directory:
            altered = corpus.cut_copies(directory, paths)
            failures += compare(pool, seed, bone, "format", directory,
                                {name: ["fmt", "--stdout", name] for name in altered})
    print(f"{time.monotonic() - started:.2f} s in all")
    for failure in failures:
        print(failure, file=sys.stderr)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
