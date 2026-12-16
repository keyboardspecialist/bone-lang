#!/usr/bin/env python3
"""Times examples/json on generated documents of 1 MB and 10 MB.

    run.py --bone build-release/bone [--runs 3] [--megabytes 1 --megabytes 10] [--mode MODE]

The documents come from tests/json_example.py's generator. Each runs with
`bone run`, `bone run --wasm` and `bone run --wasm -O`; for each the median
wall time and the largest peak resident memory are printed, as `/usr/bin/time`
reports it (`-l` on macOS, `-v` on Linux), and the output is checked against
Python's json module once. These are run by hand; examples/json/README.md
records the results.
"""

import argparse
import os
import platform
import re
import statistics
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(HERE)))
sys.path.insert(0, os.path.join(ROOT, "tests"))
import json_example  # noqa: E402

TIMEOUT_SECONDS = 600
MODES = [("interpreter", []), ("wasm", ["--wasm"]), ("wasm -O", ["--wasm", "-O"])]


def peak_bytes(stderr):
    if platform.system() == "Darwin":
        match = re.search(r"(\d+)\s+maximum resident set size", stderr)
        return int(match.group(1)) if match else None
    match = re.search(r"Maximum resident set size \(kbytes\): (\d+)", stderr)
    return int(match.group(1)) * 1024 if match else None


def measure(bone, flags, directory):
    timing = ["-l"] if platform.system() == "Darwin" else ["-v"]
    command = (["/usr/bin/time"] + timing + [bone, "run"] + flags
               + [json_example.EXAMPLE, "--dir=source=" + directory, "--", "input.json"])
    start = time.monotonic()
    try:
        done = subprocess.run(command, capture_output=True, timeout=TIMEOUT_SECONDS)
    except subprocess.TimeoutExpired:
        return None, None, None, "timeout"
    elapsed = time.monotonic() - start
    stderr = done.stderr.decode(errors="replace")
    if done.returncode != 0:
        lines = [line for line in stderr.splitlines() if line.startswith("bone")]
        return None, None, None, lines[0] if lines else f"exit {done.returncode}"
    return elapsed, peak_bytes(stderr), done.stdout, ""


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--bone", required=True)
    parser.add_argument("--runs", type=int, default=3)
    parser.add_argument("--megabytes", type=float, action="append")
    parser.add_argument("--mode", action="append", choices=[mode for mode, _ in MODES])
    options = parser.parse_args()
    failed = False
    for megabytes in options.megabytes or [1, 10]:
        data = json_example.generate(int(megabytes * (1 << 20)))
        want = json_example.expected(data)
        with tempfile.TemporaryDirectory() as directory:
            with open(os.path.join(directory, "input.json"), "wb") as handle:
                handle.write(data)
            for mode, flags in MODES:
                if options.mode and mode not in options.mode:
                    continue
                times, peaks, problem = [], [], ""
                for _ in range(options.runs):
                    elapsed, peak, output, problem = measure(options.bone, flags, directory)
                    if elapsed is None:
                        break
                    if output != want:
                        problem = "output differs from Python's json module"
                        break
                    times.append(elapsed)
                    peaks.append(peak or 0)
                label = f"{len(data) / 1e6:5.1f} MB  {mode:12}"
                if problem:
                    failed = True
                    print(f"{label} {problem}", flush=True)
                else:
                    print(f"{label} {statistics.median(times):7.2f} s "
                          f"{max(peaks) / 1e6:8.1f} MB peak", flush=True)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
