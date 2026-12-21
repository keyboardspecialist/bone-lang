#!/usr/bin/env python3
"""Checks the parser and the formatter of the compiler in compiler/ against
the recorded verdicts.

    compiler_front_end.py --bone build/bone --module build/bootstrap/b.wasm [--jobs N]

The compiler formats every Bone file of the corpus, the examples and the
prelude, and two altered copies of each, one without its middle line and one
cut short (corpus.py), as `bone fmt --stdout` does. What it makes of each
must be what tests/verdicts/format-corpus.txt and format-altered.txt record
(recorded.py): the same formatted source (its digest), or the same errors of
the lexer or the parser in the same order, in code, line, column and message.
A file without a recorded verdict, or a recorded file that is gone, fails.
The files of compiler/ have none; formatter_canonical_compiler formats them
as they are, and seed_diagnostics.py compares what the seed makes of them.

The compiler runs from --module, compiler/ built as a module (B, the
compiler `bone` embeds), with many files to each run and the runs in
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


def formats(program, directory, paths):
    """What the compiler makes of each path below directory."""
    results = {}
    # The compiler takes a directory to write modules to, which formatting
    # leaves empty.
    with tempfile.TemporaryDirectory(prefix="bone-compiler-out-") as out:
        output = program.run(["--dir=source=" + directory,
                              "--dir=prelude=" + os.path.dirname(os.path.join(corpus.ROOT, corpus.PRELUDE)),
                              "--dir=out=" + out], paths)
    at = 0
    while at < len(output):
        end = output.index(b"\n", at)
        header = output[at:end].decode()
        at = end + 1
        _, path, said, rest = header.split(" ", 3)
        if said == "ok":
            size = int(rest)
            results[path] = recorded.Formatted(("ok", recorded.digest(output[at:at + size])))
            at += size
        else:
            errors = []
            for _ in range(int(rest)):
                end = output.index(b"\n", at)
                errors.append(output[at:end].decode())
                at = end + 1
            results[path] = recorded.Formatted(("error", errors))
    return results


def submit(pool, program, directory, paths):
    """Starts the runs that format paths below directory."""
    return [pool.submit(formats, program, directory, batch) for batch in bone_runs.batches(directory, paths)]


def gathered(runs):
    found = {}
    for run in runs:
        found.update(run.result())
    return found


def recorded_files():
    return [path for path in corpus.files() if not corpus.of_the_compiler(path)]


def lines(verdict):
    """A verdict as lines to compare."""
    if verdict is None:
        return ["nothing"]
    said, detail = verdict.data
    return ["ok " + detail] if said == "ok" else detail


def compare(tree, paths, found):
    expected = recorded.read_formats(tree)
    failures = recorded.missing(paths, expected, tree) + recorded.unexplained(tree, expected)
    alike = 0
    for path in paths:
        if path not in expected:
            continue
        if path in found and found[path].data == expected[path].data:
            alike += 1
        else:
            failures.append(f"{tree} {path}:\n" + recorded.difference(lines(expected[path]), lines(found.get(path))))
    print(f"{tree}: {alike}/{len(paths)} files as recorded, {recorded.summary(expected.values())}")
    return failures


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    parser.add_argument("--bone", required=True)
    parser.add_argument("--module", required=True, help="compiler/ built as a module")
    bone_runs.add_jobs(parser)
    options = parser.parse_args()
    program = bone_runs.Program(os.path.abspath(options.bone), os.path.abspath(options.module))
    started = time.monotonic()
    paths = recorded_files()
    with tempfile.TemporaryDirectory() as directory, bone_runs.pool(options.jobs) as pool:
        altered = list(corpus.cut_copies(directory, paths))
        runs = submit(pool, program, corpus.ROOT, paths)
        altered_runs = submit(pool, program, directory, altered)
        failures = compare("format-corpus", paths, gathered(runs))
        failures += compare("format-altered", altered, gathered(altered_runs))
    print(f"{time.monotonic() - started:.2f} s in all")
    for failure in failures:
        print(failure, file=sys.stderr)
    if failures:
        print(recorded.ADVICE, file=sys.stderr)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
