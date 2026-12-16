#!/usr/bin/env python3
"""Checks the Bone front end in compiler/ against the C compiler.

    compiler_front_end.py --bone build/bone [--module build/compiler.wasm] [--jobs N]

The Bone parser reads every Bone file of the program corpus, the examples,
the prelude and compiler/ itself, and prints each file back as canonical
source. For a file `bone fmt` accepts, that must be what `bone fmt` prints;
for a file it rejects, the Bone front end's errors must be the C
compiler's, all of them and in order, in code, line, column and message:
those of the lexer, or else those of the parser. Two altered copies
of each file, one without its middle line and one cut short, go through the
same comparison, which reaches far more of the parser's errors than the
corpus does. The compiler runs from --module, a module `bone build` made of
compiler/, else in the interpreter; with many files to each run and the runs
and `bone fmt` in parallel. The time the runs take is printed.
"""

import argparse
import glob
import os
import re
import subprocess
import sys
import tempfile
import time

import bone_runs

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PACKAGE = os.path.join(ROOT, "compiler")
DIAGNOSTIC = re.compile(r"^.*?:(\d+:\d+: error\[[A-Z0-9-]+\]: .*)$")


def corpus():
    paths = (glob.glob(os.path.join(ROOT, "tests", "programs", "*", "*.bone"))
             + glob.glob(os.path.join(ROOT, "tests", "programs", "*", "*", "*.bone"))
             + glob.glob(os.path.join(ROOT, "examples", "*", "*.bone"))
             + glob.glob(os.path.join(ROOT, "compiler", "*.bone"))
             + [os.path.join(ROOT, "src", "prelude.bone")])
    return sorted(os.path.relpath(path, ROOT) for path in paths)


def in_c(bone, directory, path):
    """What `bone fmt` makes of path: ("ok", text) or ("error", errors)."""
    done = subprocess.run([bone, "fmt", "--stdout", os.path.join(directory, path)],
                          capture_output=True)
    if done.returncode == 0:
        return ("ok", done.stdout)
    errors = []
    for line in done.stderr.decode(errors="replace").splitlines():
        match = DIAGNOSTIC.match(line)
        if match:
            errors.append(match.group(1))
    if not errors:
        raise RuntimeError(f"bone fmt {path}: {done.stderr.decode(errors='replace')}")
    return ("error", errors)


def in_bone(program, directory, paths):
    """What the Bone front end makes of each path below directory, and the
    time it takes."""
    results = {}
    start = time.monotonic()
    # The compiler takes a directory to write modules to, which formatting
    # leaves empty.
    with tempfile.TemporaryDirectory(prefix="bone-compiler-out-") as out:
        output = program.run(["--dir=source=" + directory, "--dir=prelude=" + os.path.join(ROOT, "src"),
                              "--dir=out=" + out], paths)
    elapsed = time.monotonic() - start
    at = 0
    while at < len(output):
        end = output.index(b"\n", at)
        header = output[at:end].decode()
        at = end + 1
        _, path, verdict, rest = header.split(" ", 3)
        if verdict == "ok":
            size = int(rest)
            results[path] = ("ok", output[at:at + size])
            at += size
        else:
            count = int(rest)
            errors = []
            for _ in range(count):
                end = output.index(b"\n", at)
                errors.append(output[at:end].decode())
                at = end + 1
            results[path] = ("error", errors)
    return results, elapsed


def variants(directory, paths):
    """Writes two altered copies of each file to directory, which mostly do
    not parse: one without its middle line, one cut off after two thirds of
    its lines. Returns their names."""
    names = []
    for path in paths:
        with open(os.path.join(ROOT, path), "rb") as handle:
            lines = handle.read().split(b"\n")
        if len(lines) < 4:
            continue
        stem = path.replace(os.sep, "__")[:-len(".bone")]
        middle = len(lines) // 2
        for suffix, text in [("dropped", lines[:middle] + lines[middle + 1:]),
                             ("cut", lines[:2 * len(lines) // 3])]:
            name = f"{stem}.{suffix}.bone"
            with open(os.path.join(directory, name), "wb") as handle:
                handle.write(b"\n".join(text))
            names.append(name)
    return names


def submit(pool, bone, program, directory, paths):
    """Starts the comparison of the two front ends on paths below
    directory."""
    runs = [pool.submit(in_bone, program, directory, batch) for batch in bone_runs.batches(directory, paths)]
    return paths, runs, {path: pool.submit(in_c, bone, directory, path) for path in paths}


def compare(paths, runs, checks):
    got = {}
    elapsed = 0.0
    for run in runs:
        results, seconds = run.result()
        got.update(results)
        elapsed += seconds
    failures = []
    formatted = 0
    errors = 0
    for path in paths:
        expected = checks[path].result()
        formatted += expected[0] == "ok"
        if expected[0] == "error":
            errors += len(expected[1])
        if got.get(path) != expected:
            failures.append(f"{path}:\n  C: {expected!r:.1000}\n  Bone: {got.get(path)!r:.1000}")
    print(f"{len(paths) - len(failures)}/{len(paths)} alike "
          f"({formatted} formatted, {len(paths) - formatted} rejected with {errors} errors) "
          f"in {elapsed:.2f} s of runs")
    return failures


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--bone", required=True)
    parser.add_argument("--module", help="compiler/ built with `bone build`")
    bone_runs.add_jobs(parser)
    options = parser.parse_args()
    bone = os.path.abspath(options.bone)
    program = bone_runs.Program(bone, os.path.abspath(options.module) if options.module else PACKAGE)

    print("wasm module" if options.module else "interpreter")
    paths = corpus()
    with tempfile.TemporaryDirectory() as directory, bone_runs.pool(options.jobs) as pool:
        corpus_work = submit(pool, bone, program, ROOT, paths)
        altered_work = submit(pool, bone, program, directory, variants(directory, paths))
        print("corpus: ", end="")
        failures = compare(*corpus_work)
        print("altered: ", end="")
        failures += compare(*altered_work)
    for failure in failures:
        print(failure, file=sys.stderr)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
