#!/usr/bin/env python3
"""Runs examples/lexer, which counts the tokens of each kind with the lexer
of compiler/, on a 1 MB input, the lexer's own source repeated: every count
must be that of one copy times the number of copies. Prints the time it takes.

    lexer_example.py --bone build/bone

The example is built once and its module runs twice.
"""

import argparse
import os
import sys
import tempfile
import time

import bone_runs
import corpus


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    parser.add_argument("--bone", required=True)
    options = parser.parse_args()
    bone = os.path.abspath(options.bone)
    with open(os.path.join(corpus.ROOT, "compiler", "lexer.bone"), encoding="utf-8") as handle:
        sample = handle.read()
    copies = (1 << 20) // len(sample.encode()) + 1
    with tempfile.TemporaryDirectory() as directory:
        example = os.path.join(corpus.ROOT, "examples", "lexer")
        program = bone_runs.Program(bone, bone_runs.built(bone, example, os.path.join(directory, "lexer.wasm")))
        once = [line.split() for line in program.run([], [sample, "1"]).decode().splitlines()]
        start = time.monotonic()
        got = program.run([], [sample, str(copies)]).decode()
        elapsed = time.monotonic() - start
    expected = "".join(f"{kind} {int(count) * copies}\n" for kind, count in once)
    print(f"{copies * len(sample.encode())} bytes in {elapsed:.2f} s")
    if got != expected or not any(int(count) for _, count in once):
        print(f"expected {expected!r}\ngot {got!r}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
