#!/usr/bin/env python3
"""Checks examples/lexer, which counts tokens with the Bone lexer of compiler/,
against the C lexer.

    lexer_example.py --bone build/bone --counts build/bone_lexer_counts [--wasm [--builder build/compiler.wasm]] [--jobs N]

Every Bone file of the program corpus and the examples is lexed by both, and
the number of tokens of each kind must agree. Then a 1 MB input, the
lexer's own source repeated, is lexed, and the time it takes is printed.

Without --wasm the example runs in the interpreter. With --wasm it is built
once and its module lexes every file and the 1 MB input; the interpreter
lexes one file, whose counts must agree as well. The runs go in parallel.
"""

import argparse
import glob
import os
import subprocess
import sys
import tempfile
import time

import bone_runs

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXAMPLE = os.path.join(ROOT, "examples", "lexer")


def lex_in_c(counts, path):
    done = subprocess.run([counts, path], capture_output=True)
    if done.returncode != 0:
        raise RuntimeError(f"{counts} {path} failed: {done.stderr.decode(errors='replace')}")
    return done.stdout.decode()


def compare(program, counts, path):
    """A failure when program and the C lexer count the tokens of path
    differently, else None; None for a file with a NUL byte, which a
    program argument cannot hold."""
    with open(path, "rb") as handle:
        data = handle.read()
    if b"\0" in data:
        return None
    expected = lex_in_c(counts, path)
    got = program.run([], [os.fsdecode(data), "1"]).decode()
    if got != expected:
        return (f"{os.path.relpath(path, ROOT)}:\n  C lexer: {expected!r}\n"
                f"  Bone lexer: {got!r}")
    return None


def large(program, counts, label):
    """Lexes 1 MB of the lexer's own source; what to print, and a failure
    or None."""
    sample_path = os.path.join(ROOT, "compiler", "lexer.bone")
    with open(sample_path, "rb") as handle:
        sample = os.fsdecode(handle.read())
    copies = (1 << 20) // len(sample.encode()) + 1
    once = lex_in_c(counts, sample_path)
    expected = "".join(f"{line.split()[0]} {int(line.split()[1]) * copies}\n"
                       for line in once.splitlines())
    start = time.monotonic()
    got = program.run([], [sample, str(copies)]).decode()
    elapsed = time.monotonic() - start
    timing = f"{label}: {copies * len(sample.encode())} bytes in {elapsed:.2f} s"
    if got != expected:
        return timing, f"1 MB input in {label}:\n  expected {expected!r}\n  got {got!r}"
    return timing, None


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--bone", required=True)
    parser.add_argument("--counts", required=True)
    parser.add_argument("--wasm", action="store_true")
    parser.add_argument("--builder", metavar="COMPILER_WASM",
                        help="with --wasm, build the example with this module of the Bone compiler")
    bone_runs.add_jobs(parser)
    options = parser.parse_args()
    bone = os.path.abspath(options.bone)

    paths = sorted(glob.glob(os.path.join(ROOT, "tests", "programs", "*", "*.bone"))
                   + glob.glob(os.path.join(ROOT, "examples", "*", "*.bone")))
    interpreter = bone_runs.Program(bone, EXAMPLE)
    with tempfile.TemporaryDirectory() as directory, bone_runs.pool(options.jobs) as pool:
        if options.wasm:
            module = bone_runs.built(bone, EXAMPLE, os.path.join(directory, "lexer.wasm"),
                                     compiler=options.builder and os.path.abspath(options.builder))
            program, label = bone_runs.Program(bone, module), "wasm"
        else:
            program, label = interpreter, "interpreter"
        timed = pool.submit(large, program, options.counts, label)
        files = [pool.submit(compare, program, options.counts, path) for path in paths]
        # The interpreter, which the module must agree with, on one file.
        one = os.path.join(EXAMPLE, "main.bone")
        agreed = pool.submit(compare, interpreter, options.counts, one) if options.wasm else None
        failures = [failure for failure in (future.result() for future in files) if failure]
        print(f"{len(paths) - len(failures)}/{len(paths)} files lexed alike in {label}")
        if agreed is not None:
            failure = agreed.result()
            print(f"{os.path.relpath(one, ROOT)} lexed {'differently' if failure else 'alike'} "
                  f"in the interpreter")
            failures += [failure] if failure else []
        timing, failure = timed.result()
        print(timing)
        failures += [failure] if failure else []

    for failure in failures:
        print(failure, file=sys.stderr)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
