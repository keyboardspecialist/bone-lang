#!/usr/bin/env python3
"""Checks examples/lexer, which counts tokens with the Bone lexer of compiler/,
against the C lexer.

    lexer_example.py --bone build/bone --counts build/bone_lexer_counts [--wasm]

Every Bone file of the program corpus and the examples is lexed by both, and
the number of tokens of each kind must agree. Then a 1 MB input, the
lexer's own source repeated, is lexed in the interpreter (and with --wasm
in WebAssembly as well), and the time each takes is printed.
"""

import argparse
import glob
import os
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXAMPLE = os.path.join(ROOT, "examples", "lexer")


def lex_in_bone(bone, backend, source, copies):
    command = [bone, "run"] + (["--wasm"] if backend == "wasm" else []) + [
        EXAMPLE, "--", source, str(copies)]
    done = subprocess.run(command, capture_output=True)
    if done.returncode != 0:
        raise RuntimeError(f"{' '.join(command[:4])} failed: {done.stderr.decode(errors='replace')}")
    return done.stdout.decode()


def lex_in_c(counts, path):
    done = subprocess.run([counts, path], capture_output=True)
    if done.returncode != 0:
        raise RuntimeError(f"{counts} {path} failed: {done.stderr.decode(errors='replace')}")
    return done.stdout.decode()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--bone", required=True)
    parser.add_argument("--counts", required=True)
    parser.add_argument("--wasm", action="store_true")
    options = parser.parse_args()

    paths = sorted(glob.glob(os.path.join(ROOT, "tests", "programs", "*", "*.bone"))
                   + glob.glob(os.path.join(ROOT, "examples", "*", "*.bone")))
    failures = []
    for path in paths:
        with open(path, "rb") as handle:
            data = handle.read()
        # A program argument cannot hold a NUL byte.
        if b"\0" in data:
            continue
        expected = lex_in_c(options.counts, path)
        got = lex_in_bone(options.bone, "interpreter", os.fsdecode(data), 1)
        if got != expected:
            failures.append(f"{os.path.relpath(path, ROOT)}:\n  C lexer: {expected!r}\n"
                            f"  Bone lexer: {got!r}")
    print(f"{len(paths) - len(failures)}/{len(paths)} files lexed alike")

    sample_path = os.path.join(ROOT, "compiler", "lexer.bone")
    with open(sample_path, "rb") as handle:
        sample = os.fsdecode(handle.read())
    copies = (1 << 20) // len(sample.encode()) + 1
    once = lex_in_c(options.counts, sample_path)
    expected = "".join(f"{line.split()[0]} {int(line.split()[1]) * copies}\n"
                       for line in once.splitlines())
    for backend in ["interpreter"] + (["wasm"] if options.wasm else []):
        start = time.monotonic()
        got = lex_in_bone(options.bone, backend, sample, copies)
        elapsed = time.monotonic() - start
        print(f"{backend}: {copies * len(sample.encode())} bytes in {elapsed:.2f} s")
        if got != expected:
            failures.append(f"1 MB input in {backend}:\n  expected {expected!r}\n  got {got!r}")

    for failure in failures:
        print(failure, file=sys.stderr)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
