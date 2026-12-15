#!/usr/bin/env python3
"""Checks the Bone front end in compiler/ against the C compiler.

    compiler_front_end.py --bone build/bone [--wasm]

The Bone parser reads every Bone file of the program corpus, the examples,
the prelude and compiler/ itself, and prints each file back as canonical
source. For a file `bone fmt` accepts, that must be what `bone fmt` prints;
for a file it rejects, the Bone front end's errors must be the C
compiler's, all of them and in order, in code, line, column and message:
those of the lexer, or else those of the parser. Two altered copies
of each file, one without its middle line and one cut short, go through the
same comparison, which reaches far more of the parser's errors than the
corpus does. The program runs in WebAssembly with --wasm, else in the
interpreter, and the time it takes is printed.
"""

import argparse
import glob
import os
import re
import subprocess
import sys
import tempfile
import time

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


def in_bone(bone, wasm, directory, paths):
    """What the Bone front end makes of each path below directory, and the
    time it takes."""
    results = {}
    elapsed = 0.0
    # A run takes at most 256 arguments.
    for first in range(0, len(paths), 250):
        command = [bone, "run"] + (["--wasm"] if wasm else []) + [
            PACKAGE, "--dir=source=" + directory, "--dir=prelude=" + os.path.join(ROOT, "src"),
            "--"] + paths[first:first + 250]
        start = time.monotonic()
        done = subprocess.run(command, capture_output=True)
        elapsed += time.monotonic() - start
        if done.returncode != 0:
            raise RuntimeError(f"bone run compiler exited with {done.returncode}: "
                               f"{done.stderr.decode(errors='replace')}")
        output = done.stdout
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


def compare(bone, wasm, directory, paths):
    got, elapsed = in_bone(bone, wasm, directory, paths)
    failures = []
    formatted = 0
    errors = 0
    for path in paths:
        expected = in_c(bone, directory, path)
        formatted += expected[0] == "ok"
        if expected[0] == "error":
            errors += len(expected[1])
        if got.get(path) != expected:
            failures.append(f"{path}:\n  C: {expected!r:.1000}\n  Bone: {got.get(path)!r:.1000}")
    print(f"{len(paths) - len(failures)}/{len(paths)} alike "
          f"({formatted} formatted, {len(paths) - formatted} rejected with {errors} errors) "
          f"in {elapsed:.2f} s")
    return failures


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--bone", required=True)
    parser.add_argument("--wasm", action="store_true")
    options = parser.parse_args()

    print("wasm" if options.wasm else "interpreter")
    paths = corpus()
    print("corpus: ", end="")
    failures = compare(options.bone, options.wasm, ROOT, paths)
    with tempfile.TemporaryDirectory() as directory:
        print("altered: ", end="")
        failures += compare(options.bone, options.wasm, directory, variants(directory, paths))
    for failure in failures:
        print(failure, file=sys.stderr)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
