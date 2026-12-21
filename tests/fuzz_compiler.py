#!/usr/bin/env python3
"""Feeds the compiler broken programs, which it must reject or build, never
fail on.

    tests/fuzz_compiler.py --bone build/bone --module build/bootstrap/b.wasm
        [--runs N] [--seed S] [--failures DIR] [--jobs N]

Each input is a Bone file of the corpus or the examples with one to four
random edits: tokens dropped, repeated, swapped or taken from another file,
lines dropped, repeated or taken from another file, the end cut off, bytes
changed. Input I of seed S is always the same. Each is the one file of a
package, which the compiler, compiler/ built as a module (B, the compiler
`bone` embeds), checks and builds. An input fails

- when the compiler does not end by itself: a runtime error, a trap, an exit
  status, or more steps than STEPS, far above what any file of the corpus
  takes;
- when it reports an error of its own (`BONE-INTERNAL-…`) or a construct its
  back end does not support;
- when the module it builds is one the engine refuses to run.

A failing input is written to DIR and named on standard error; the exit
status is 1. Coverage does not guide the edits: the engine compiles the
compiler to machine code that a coverage-guided fuzzer does not see into.
"""

import argparse
import os
import random
import re
import subprocess
import sys
import tempfile
import time

import bone_runs
import corpus

# Steps of `bone run --max-steps` one input, and one batch, may take.
STEPS = 20_000_000_000
# Inputs to a run of the compiler.
BATCH = 125
# Longer files take most of the time and nest no differently.
LONGEST = 16384
# Spends the compiler's whole recursion search on purpose, 11 times over, as
# much as a thousand other files.
SEARCH_LIMIT = "tests/programs/recursion_graph_rejected/search_limit.bone"
TOKEN = re.compile(rb'[A-Za-z_][A-Za-z0-9_]*|0x[0-9a-fA-F]+|[0-9]+|"(?:[^"\\\n]|\\.)*"|//[^\n]*|\s+|.', re.DOTALL)
ODD_BYTES = [b"\0", b"\x01", b"\xff", b"\xc3\xa9", b"\xe2\x80\xa8", b'"', b"\\", b"\r", b"'"]
ODD_TOKENS = [b"9223372036854775807", b"9223372036854775808", b"0", b"-", b"_", b"Self", b"result", b"never", b"()"]


def edited(text, other, chance):
    """text with one random edit, which may take something from other."""
    kind = chance.randrange(12)
    if kind < 6:
        tokens = TOKEN.findall(text) or [b""]
        at = chance.randrange(len(tokens))
        if kind == 0:
            del tokens[at]
        elif kind == 1:
            tokens.insert(at, tokens[at])
        elif kind == 2:
            swapped = chance.randrange(len(tokens))
            tokens[at], tokens[swapped] = tokens[swapped], tokens[at]
        elif kind == 3:
            tokens[at] = chance.choice(TOKEN.findall(other) or [b""])
        elif kind == 4:
            tokens[at] = chance.choice(ODD_TOKENS)
        else:
            tokens[at] = tokens[at] * chance.choice([2, 70, 300])
        return b"".join(tokens)
    if kind < 10:
        lines = text.split(b"\n")
        at = chance.randrange(len(lines))
        if kind == 6:
            del lines[at:at + chance.randrange(1, 4)]
        elif kind == 7:
            lines.insert(at, lines[at])
        elif kind == 8:
            taken = other.split(b"\n")
            start = chance.randrange(len(taken))
            lines[at:at] = taken[start:start + chance.randrange(1, 12)]
        else:
            lines = lines[:at]
        return b"\n".join(lines)
    at = chance.randrange(len(text) + 1)
    return text[:at] + chance.choice(ODD_BYTES) + text[at + (kind == 10):]


def generated(seeds, seed, index):
    """Input index of seed: the path it was made from, and its bytes."""
    chance = random.Random(f"{seed}:{index}")
    path, text = chance.choice(seeds)
    for _ in range(chance.randrange(1, 5)):
        changed = edited(text, chance.choice(seeds)[1], chance)
        if well_formed(changed):
            text = changed
    return path, text


def well_formed(text):
    """Whether text is UTF-8, as a source file is. The specification does
    not say what a file that is not reports outside its literals, and the
    compiler stops on one (docs/design/open-spec-gaps.md, section 11)."""
    try:
        text.decode()
    except UnicodeDecodeError:
        return False
    return True


def compiled(bone, module, root, names):
    """What is wrong with what the compiler makes of the packages names
    below root: None when the run itself fails, else a dict from each name to
    its fault or None."""
    with tempfile.TemporaryDirectory(prefix="bone-fuzz-out-") as out:
        done = subprocess.run([bone, "run", f"--max-steps={STEPS}", "--dir=source=" + root,
                               "--dir=prelude=" + os.path.dirname(os.path.join(corpus.ROOT, corpus.PRELUDE)),
                               "--dir=out=" + out, module, "--", "--build"] + names, capture_output=True)
        if done.returncode != 0:
            if len(names) > 1:
                return None
            return {names[0]: f"the compiler exited with {done.returncode}: " + done.stderr.decode(errors="replace")[:400]}
        found = {}
        for section in ("\n" + done.stdout.decode(errors="replace")).split("\n@@ ")[1:]:
            name, kind, _ = section.split("\n", 1)[0].split(" ", 2)
            fault = None
            if "BONE-INTERNAL" in section or kind == "unsupported":
                fault = section[:400]
            elif kind == "built":
                ran = subprocess.run([bone, "run", "--max-steps=1000000", "--max-memory=64",
                                      os.path.join(out, name + ".wasm")], capture_output=True, stdin=subprocess.DEVNULL)
                if ran.returncode < 0 or b"Wasm backend" in ran.stderr:
                    fault = "the engine refuses the module: " + ran.stderr.decode(errors="replace")[:400]
            found[name] = fault
        for name in names:
            found.setdefault(name, "the compiler reported nothing")
        return found


def batch_faults(bone, module, seeds, seed, indices):
    """The faults of the inputs at indices: (index, path, bytes, fault)."""
    with tempfile.TemporaryDirectory(prefix="bone-fuzz-") as root:
        inputs = {}
        for index in indices:
            path, text = generated(seeds, seed, index)
            name = f"p{index}"
            os.mkdir(os.path.join(root, name))
            with open(os.path.join(root, name, "input.bone"), "wb") as handle:
                handle.write(text)
            inputs[name] = (index, path, text)
        found = compiled(bone, module, root, list(inputs))
        if found is None:
            # Something in the batch stopped the compiler: one at a time.
            found = {}
            for name in inputs:
                found.update(compiled(bone, module, root, [name]))
        return [(*inputs[name], fault) for name, fault in found.items() if fault is not None]


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    parser.add_argument("--bone", required=True)
    parser.add_argument("--module", required=True, help="compiler/ built as a module")
    parser.add_argument("--runs", type=int, default=1000, help="how many inputs (default 1000)")
    parser.add_argument("--seed", type=int, default=1)
    parser.add_argument("--failures", default="fuzz-failures", help="where failing inputs are written")
    bone_runs.add_jobs(parser)
    options = parser.parse_args()
    bone = os.path.abspath(options.bone)
    module = os.path.abspath(options.module)
    seeds = []
    for path in corpus.files():
        with open(os.path.join(corpus.ROOT, path), "rb") as handle:
            text = handle.read()
        if len(text) <= LONGEST and path != SEARCH_LIMIT:
            seeds.append((path, text))
    started = time.monotonic()
    faults = []
    with bone_runs.pool(options.jobs) as pool:
        indices = range(options.runs)
        runs = [pool.submit(batch_faults, bone, module, seeds, options.seed, indices[start:start + BATCH])
                for start in range(0, options.runs, BATCH)]
        for run in runs:
            faults += run.result()
    for index, path, text, fault in faults:
        os.makedirs(options.failures, exist_ok=True)
        written = os.path.join(options.failures, f"seed{options.seed}-{index}.bone")
        with open(written, "wb") as handle:
            handle.write(text)
        print(f"{written} (from {path}): {fault}", file=sys.stderr)
    print(f"{options.runs - len(faults)}/{options.runs} inputs of seed {options.seed} rejected or built "
          f"in {time.monotonic() - started:.1f} s")
    return 1 if faults else 0


if __name__ == "__main__":
    sys.exit(main())
