#!/usr/bin/env python3
"""Times the memory benchmarks in this directory.

    run.py --bone build/bone [--runs 5] [--only NAME] [--mode MODE]

Each program, and examples/lexer on a 4 MB input, runs with `bone run`, `bone run --wasm` and `bone run --wasm -O`.
For each the median wall time of the runs and the largest peak resident
memory are printed, as `/usr/bin/time` reports it (`-l` on macOS, `-v` on
Linux). A run that fails or times out prints its error instead. These are run
by hand; docs/wasm-backend.md records the results.
"""

import argparse
import os
import platform
import re
import statistics
import subprocess
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(HERE)))
LEXER = os.path.join(ROOT, "examples", "lexer")
with open(os.path.join(ROOT, "compiler", "lexer.bone"), encoding="utf-8") as source:
    LEXER_SOURCE = source.read()
TIMEOUT_SECONDS = 120

BENCHMARKS = [
    ("list_build", ["200000"]),
    ("map_keys", ["4000"]),
    ("text_build", ["200000"]),
    ("text_churn", ["16384"]),
    ("field_append", ["400000"]),
    ("state_threading", ["100000"]),
    ("deep_chain", ["200000", "50"]),
    # examples/lexer over the source of its lexer repeated to 4 MB.
    ("lexer", [LEXER_SOURCE, str((4 << 20) // len(LEXER_SOURCE.encode()) + 1)]),
]

MODES = [("interpreter", []), ("wasm", ["--wasm"]), ("wasm -O", ["--wasm", "-O"])]


def peak_bytes(stderr):
    if platform.system() == "Darwin":
        match = re.search(r"(\d+)\s+maximum resident set size", stderr)
        return int(match.group(1)) if match else None
    match = re.search(r"Maximum resident set size \(kbytes\): (\d+)", stderr)
    return int(match.group(1)) * 1024 if match else None


def measure(bone, flags, program, arguments):
    timing = ["-l"] if platform.system() == "Darwin" else ["-v"]
    command = ["/usr/bin/time"] + timing + [bone, "run"] + flags + [program, "--"] + arguments
    start = time.monotonic()
    try:
        done = subprocess.run(command, capture_output=True, text=True, timeout=TIMEOUT_SECONDS)
    except subprocess.TimeoutExpired:
        return None, None, "timeout"
    elapsed = time.monotonic() - start
    if done.returncode != 0:
        lines = [line for line in done.stderr.splitlines() if line.startswith("bone")]
        return None, None, lines[0] if lines else f"exit {done.returncode}"
    lines = done.stdout.strip().splitlines()
    return elapsed, peak_bytes(done.stderr), lines[0] if lines else ""


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--bone", required=True)
    parser.add_argument("--runs", type=int, default=5)
    parser.add_argument("--only", action="append")
    parser.add_argument("--mode", action="append", choices=[mode for mode, _ in MODES])
    options = parser.parse_args()
    for name, arguments in BENCHMARKS:
        if options.only and name not in options.only:
            continue
        program = LEXER if name == "lexer" else os.path.join(HERE, name + ".bone")
        for mode, flags in MODES:
            if options.mode and mode not in options.mode:
                continue
            times, peaks, output = [], [], ""
            for _ in range(options.runs):
                elapsed, peak, output = measure(options.bone, flags, program, arguments)
                if elapsed is None:
                    break
                times.append(elapsed)
                peaks.append(peak or 0)
            if len(times) < options.runs:
                print(f"{name:16} {mode:12} {output}", flush=True)
            else:
                print(f"{name:16} {mode:12} {statistics.median(times):7.2f} s "
                      f"{max(peaks) / 1e6:8.1f} MB   {output}", flush=True)


if __name__ == "__main__":
    main()
