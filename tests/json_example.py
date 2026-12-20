#!/usr/bin/env python3
"""Checks examples/json, a JSON reader and formatter written in Bone, on a
large generated input.

    json_example.py --bone build/bone [--megabytes 4] [--wasm [--builder build/compiler.wasm]]

A deterministic document of about the given size, with irregular whitespace,
escapes of every kind, surrogate pairs, non-ASCII text, deep nesting, large
integers and decimals, is formatted by the example in the interpreter, or
with --wasm by its module built once, while the interpreter formats a
document of a 16th of the size. Its output must be exactly what
Python's `json.dumps(json.loads(input), indent=2, ensure_ascii=False)` writes,
plus a line feed. The generator avoids what the two treat differently:
duplicate keys, and numbers whose Python float spelling differs from the
source (exponents, trailing zeros). The time each run takes is printed.
"""

import argparse
import concurrent.futures
import json
import os
import random
import subprocess
import sys
import tempfile
import time

import bone_runs

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXAMPLE = os.path.join(ROOT, "examples", "json")

WORDS = ["alpha", "beta", "gamma", "delta", "naïve", "café", "Ωmega", "日本語",
         "emoji 😀", "tab\there", "quote\"d", "back\\slash", "line\nbreak", "bell\u0007",
         "nul\u0000", "slash/", "\u007f", " sep", "mixed 𝄞 clef"]


def space(rng):
    return rng.choice(["", "", "", " ", "\n", "\t", "\r\n", "  \n    "])


def string(rng, value):
    """value as a JSON string, each character escaped at random where JSON allows."""
    out = ['"']
    for char in value:
        code = ord(char)
        short = {'"': '\\"', "\\": "\\\\", "\b": "\\b", "\f": "\\f", "\n": "\\n",
                 "\r": "\\r", "\t": "\\t"}
        choice = rng.random()
        if char in short and choice < 0.5:
            out.append(short[char])
        elif char in short or code < 0x20 or choice < 0.1:
            if code >= 0x10000:
                high = 0xD800 + ((code - 0x10000) >> 10)
                low = 0xDC00 + ((code - 0x10000) & 0x3FF)
                out.append(f"\\u{high:04x}\\u{low:04X}")
            else:
                out.append(f"\\u{code:04x}" if choice < 0.05 else f"\\u{code:04X}")
        elif char == "/" and choice < 0.5:
            out.append("\\/")
        else:
            out.append(char)
    out.append('"')
    return "".join(out)


def number(rng):
    kind = rng.random()
    if kind < 0.5:
        return str(rng.randint(-1000, 100000))
    if kind < 0.6:
        return str(rng.choice([2**63 - 1, -2**63, 2**63, -2**63 - 1, 10**30, 0]))
    while True:
        text = f"{rng.randint(-99999, 99999)}.{rng.randint(1, 999)}"
        if repr(float(text)) == text:
            return text


def value(rng, depth):
    kind = rng.random()
    if depth > 6 or kind < 0.45:
        scalar = rng.random()
        if scalar < 0.35:
            return number(rng)
        if scalar < 0.75:
            return string(rng, " ".join(rng.choice(WORDS) for _ in range(rng.randint(0, 4))))
        return rng.choice(["true", "false", "null"])
    if kind < 0.7:
        items = [value(rng, depth + 1) for _ in range(rng.randint(0, 6))]
        return "[" + space(rng) + ("," + space(rng)).join(items) + space(rng) + "]"
    keys = rng.sample(WORDS + [f"key{index}" for index in range(20)], rng.randint(0, 6))
    members = [string(rng, key) + space(rng) + ":" + space(rng) + value(rng, depth + 1)
               for key in keys]
    return "{" + space(rng) + ("," + space(rng)).join(members) + space(rng) + "}"


def generate(size, seed=8259):
    """A JSON document of at least size bytes: an array of generated values,
    with one value nested 500 deep."""
    rng = random.Random(seed)
    parts = ["[" * 500 + "1" + "]" * 500]
    total = 0
    while total < size:
        part = value(rng, 0)
        parts.append(part)
        total += len(part.encode()) + 2
    return (" [\n" + ",\n".join(parts) + "\n]\n").encode()


def expected(data):
    return (json.dumps(json.loads(data), indent=2, ensure_ascii=False) + "\n").encode()


def run(bone, target, directory, name):
    command = [bone, "run", "--dir=source=" + directory, target, "--", name]
    start = time.monotonic()
    done = subprocess.run(command, capture_output=True)
    elapsed = time.monotonic() - start
    if done.returncode != 0:
        raise RuntimeError(f"{' '.join(command)} exited with {done.returncode}: "
                           f"{done.stderr.decode(errors='replace')}")
    return done.stdout, elapsed


def check(bone, mode, target, directory, name, data):
    """Formats data, written to name in directory, with target; what to
    print, and a failure or None."""
    with open(os.path.join(directory, name), "wb") as handle:
        handle.write(data)
    got, elapsed = run(bone, target, directory, name)
    timing = f"{mode}: {len(data)} bytes in {elapsed:.2f} s"
    want = expected(data)
    if got == want:
        return timing, None
    where = next((index for index, (a, b) in enumerate(zip(got, want)) if a != b), min(len(got), len(want)))
    return timing, (f"{mode}: output differs from json.dumps at byte {where}: "
                    f"{got[max(0, where - 40):where + 40]!r} != {want[max(0, where - 40):where + 40]!r}")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--bone", required=True)
    parser.add_argument("--megabytes", type=float, default=4)
    parser.add_argument("--wasm", action="store_true")
    parser.add_argument("--builder", metavar="COMPILER_WASM",
                        help="with --wasm, build the example with this module of the Bone compiler")
    options = parser.parse_args()
    bone = os.path.abspath(options.bone)

    size = int(options.megabytes * (1 << 20))
    failures = []
    with tempfile.TemporaryDirectory() as directory, concurrent.futures.ThreadPoolExecutor(2) as pool:
        if options.wasm:
            module = bone_runs.built(bone, EXAMPLE, os.path.join(directory, "json.wasm"),
                                     compiler=options.builder and os.path.abspath(options.builder))
            runs = [("interpreter", EXAMPLE, generate(size // 16)), ("wasm", module, generate(size))]
        else:
            runs = [("interpreter", EXAMPLE, generate(size))]
        work = [pool.submit(check, bone, mode, target, directory, mode + ".json", data)
                for mode, target, data in runs]
        for future in work:
            timing, failure = future.result()
            print(timing)
            failures += [failure] if failure else []
    for failure in failures:
        print(failure, file=sys.stderr)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
