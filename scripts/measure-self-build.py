#!/usr/bin/env python3
"""Measures the compiler in compiler/ built by itself against the compiler
the C back end builds (docs/design/bone-wasm-backend.md, section 9, stage 5).

    scripts/measure-self-build.py --bone build-wasm/bone [--runs 3] [--skip-programs]

It builds each stage once, in a scratch directory:

  stage 1 -O   `bone build -O compiler`, the C back end with Binaryen's optimizer
  stage 1      `bone build compiler`, the C back end without it
  stage 2      compiler/ built by running stage 1 -O (`--build compiler`)
  stage 3      compiler/ built by running stage 2

and checks that stage 1 without -O builds the same stage 2 and that stage 2
equals stage 3 byte for byte (the fixed point). Then, each the median of
--runs runs of wall time and of processor time, with the largest peak
resident memory:

  - each stage run with no arguments, which is Wasmtime compiling and
    instantiating it;
  - each stage compiling compiler/, a typical corpus program and
    examples/lexer (which depends on compiler/), and `bone build` (with and
    without -O) doing the same;
  - stage 2's time by phase, from the compiler's own modes: a run with no
    arguments (Wasmtime compiling and instantiating the module), `--resolve`
    (loading, parsing and resolving), `--types`, `--ownership` (every check)
    and `--build`, on compiler/ and on the typical program;
  - the programs of tests/stress/memory/ and examples/lexer, built by the C
    back end with and without -O and by stage 2, run on the same inputs as
    tests/stress/memory/run.py, and two programs of checked arithmetic and
    calls (fibonacci of 35, 300 million remainders); their outputs must
    agree.

Needs a Wasm build. Wall times are noisy on a loaded machine: the script
prints the load average before and after. These are run by hand;
compiler/README.md records the results.
"""

import argparse
import os
import platform
import re
import resource
import shutil
import statistics
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tests", "stress", "memory"))
import run as memory  # noqa: E402  (tests/stress/memory/run.py: BENCHMARKS)

TYPICAL = "tests/programs/text_to_int"
INPUTS = [("compiler", "compiler"), ("typical", TYPICAL), ("lexer", "examples/lexer")]
# Two programs of checked arithmetic and calls, where -O counts most.
MICRO = {
    "fibonacci": """module fibonacci

function fibonacci(n: Int64) -> Int64 effects { pure } decreases { n } {
    if n < 2 { return n }
    return fibonacci(n - 1) + fibonacci(n - 2)
}

@entry
public function main(console: capability Console, n: Int64) -> Int64 effects { console.write<console> } {
    console.write(to_text(fibonacci(n)) + "\\n")
    return 0
}
""",
    "remainders": """module remainders

@entry
public function main(console: capability Console, n: Int64) -> Int64 effects { console.write<console> } {
    var total = 0
    var index = 0
    while index < n decreases { n - index } {
        total += index % 7
        index += 1
    }
    console.write(to_text(total) + "\\n")
    return 0
}
""",
}
PHASES = [("module", None), ("resolve", "--resolve"), ("types", "--types"),
          ("checks", "--ownership"), ("build", "--build")]


def peak_bytes(stderr):
    if platform.system() == "Darwin":
        match = re.search(r"(\d+)\s+maximum resident set size", stderr)
        return int(match.group(1)) if match else 0
    match = re.search(r"Maximum resident set size \(kbytes\): (\d+)", stderr)
    return int(match.group(1)) * 1024 if match else 0


def processor_seconds():
    used = resource.getrusage(resource.RUSAGE_CHILDREN)
    return used.ru_utime + used.ru_stime


def timed(command):
    """Runs command under /usr/bin/time: (wall seconds, processor seconds,
    peak bytes, stdout). Wasmtime compiles a module on several threads, so
    the processor time of a launch can exceed its wall time."""
    flag = "-l" if platform.system() == "Darwin" else "-v"
    used = processor_seconds()
    start = time.monotonic()
    done = subprocess.run(["/usr/bin/time", flag] + command, capture_output=True)
    elapsed = time.monotonic() - start
    used = processor_seconds() - used
    stderr = done.stderr.decode(errors="replace")
    if done.returncode != 0:
        raise RuntimeError(f"{' '.join(command[:5])} exited with {done.returncode}: {stderr[-2000:]}")
    return elapsed, used, peak_bytes(stderr), done.stdout


def medians(runs, commands):
    """Runs each of the labeled commands runs times, interleaved run by run so
    that a change in the machine's load falls on each alike. For each label:
    (median wall seconds, median processor seconds, largest peak bytes,
    stdout of the last run)."""
    found = {label: ([], [], [], b"") for label in commands}
    for _ in range(runs):
        for label, command in commands.items():
            elapsed, processor, peak, out = timed(command)
            times, used, peaks, _ = found[label]
            times.append(elapsed)
            used.append(processor)
            peaks.append(peak)
            found[label] = (times, used, peaks, out)
    return {label: (statistics.median(times), statistics.median(used), max(peaks), out)
            for label, (times, used, peaks, out) in found.items()}


def show_all(results):
    for label, (seconds, processor, peak, _) in results.items():
        show(label, seconds, processor, peak)


def show(label, seconds, processor, peak):
    print(f"  {label:34} {seconds:7.2f} s {processor:7.2f} s cpu {peak / 1e6:8.1f} MB", flush=True)


def load():
    return " ".join(f"{value:.1f}" for value in os.getloadavg())


def compiler_run(bone, module, out, *arguments, root=ROOT):
    return [bone, "run", module, "--dir=source=" + root, "--dir=prelude=" + os.path.join(ROOT, "src"),
            "--dir=out=" + out, "--", *arguments]


def built(bone, module, out, path, root=ROOT):
    """Builds path below root with the compiler module into out: the
    module's path, the wall and processor seconds and the peak bytes."""
    elapsed, processor, peak, stdout = timed(compiler_run(bone, module, out, "--build", path, root=root))
    if f"@@ {path} built".encode() not in stdout:
        raise RuntimeError(f"{module} did not build {path}: {stdout.decode(errors='replace')[:2000]}")
    return os.path.join(out, path.replace("/", "_") + ".wasm"), elapsed, processor, peak


def first_difference(left, right):
    with open(left, "rb") as a, open(right, "rb") as b:
        x, y = a.read(), b.read()
    for index in range(min(len(x), len(y))):
        if x[index] != y[index]:
            return index
    return None if len(x) == len(y) else min(len(x), len(y))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--bone", required=True, help="bone of a Wasm build")
    parser.add_argument("--runs", type=int, default=3)
    parser.add_argument("--keep", help="build the stages in this directory and keep them")
    parser.add_argument("--skip-programs", action="store_true", help="skip the stress programs")
    options = parser.parse_args()
    bone = os.path.abspath(options.bone)
    scratch = options.keep or tempfile.mkdtemp(prefix="bone-self-build-")
    os.makedirs(scratch, exist_ok=True)
    print(f"load average {load()} ({os.cpu_count()} processors), {options.runs} runs each", flush=True)

    # The stages, each built once.
    print("stages (one build each)")
    stages = {}
    for name, flags in [("stage 1 -O", ["-O"]), ("stage 1", [])]:
        path = os.path.join(scratch, name.replace(" ", "").replace("-", "_") + ".wasm")
        elapsed, processor, peak, _ = timed([bone, "build", *flags, os.path.join(ROOT, "compiler"), "-o", path])
        stages[name] = path
        show(f"{name} by bone build", elapsed, processor, peak)
    for name, by in [("stage 2", "stage 1 -O"), ("stage 2 by stage 1", "stage 1"), ("stage 3", "stage 2")]:
        out = os.path.join(scratch, name.replace(" ", "_"))
        os.makedirs(out, exist_ok=True)
        module, elapsed, processor, peak = built(bone, stages[by], out, "compiler")
        stages[name] = module
        show(f"{name} by {by}", elapsed, processor, peak)
    for name in stages:
        print(f"  {name:34} {os.path.getsize(stages[name]):9} bytes")
    for left, right in [("stage 2", "stage 2 by stage 1"), ("stage 2", "stage 3")]:
        at = first_difference(stages[left], stages[right])
        verdict = "equal byte for byte" if at is None else f"differ from byte {at}"
        print(f"  {left} and {right}: {verdict}", flush=True)

    # Each stage compiling compiler/, a typical program and examples/lexer.
    print("compiling (median, largest peak)")
    out = os.path.join(scratch, "builds")
    os.makedirs(out, exist_ok=True)
    compared = ["stage 1 -O", "stage 1", "stage 2"]
    # No arguments: Wasmtime compiles and instantiates the module, and main returns.
    show_all(medians(options.runs, {f"nothing: {name}": compiler_run(bone, stages[name], out) for name in compared}))
    for label, path in INPUTS:
        commands = {f"{label}: bone build {' '.join(flags)}":
                    [bone, "build", *flags, os.path.join(ROOT, path), "-o", os.path.join(out, "c.wasm")]
                    for flags in [["-O"], []]}
        for name in compared:
            commands[f"{label}: {name}"] = compiler_run(bone, stages[name], out, "--build", path)
        results = medians(options.runs, commands)
        for name in compared:
            if f"@@ {path} built".encode() not in results[f"{label}: {name}"][3]:
                raise RuntimeError(f"{name} did not build {path}")
        show_all(results)

    # Stage 2 by phase: each mode does what the one before it does and more.
    print("stage 2 by phase (cumulative)")
    for label, path in INPUTS[:2]:
        show_all(medians(options.runs, {
            f"{label}: {phase}": compiler_run(bone, stages["stage 2"], out, *([] if mode is None else [mode, path]))
            for phase, mode in PHASES}))

    if not options.skip_programs:
        # The stress programs, built by each back end, then run.
        print("programs (median, largest peak)")
        builders = [("C -O", None), ("C", None), ("Bone", stages["stage 2"])]
        micro = os.path.join(scratch, "micro")
        os.makedirs(micro, exist_ok=True)
        for name, text in MICRO.items():
            with open(os.path.join(micro, name + ".bone"), "w", encoding="utf-8") as file:
                file.write(text)
        programs = [(name, arguments, ROOT, "examples/lexer" if name == "lexer" else f"tests/stress/memory/{name}.bone")
                    for name, arguments in memory.BENCHMARKS]
        programs += [("fibonacci", ["35"], micro, "fibonacci.bone"), ("remainders", ["300000000"], micro, "remainders.bone")]
        for name, arguments, root, source in programs:
            commands = {}
            for builder, module in builders:
                directory = os.path.join(scratch, "programs", builder.replace(" ", ""))
                os.makedirs(directory, exist_ok=True)
                if module is None:
                    target = os.path.join(directory, name + ".wasm")
                    flags = ["-O"] if builder == "C -O" else []
                    timed([bone, "build", *flags, os.path.join(root, source), "-o", target])
                else:
                    target = built(bone, module, directory, source, root)[0]
                commands[f"{name}: {builder}"] = [bone, "run", target, "--", *arguments]
            results = medians(options.runs, commands)
            show_all(results)
            if len({result[3] for result in results.values()}) != 1:
                print(f"  {name}: the outputs differ", flush=True)

    print(f"load average {load()}")
    if not options.keep:
        shutil.rmtree(scratch)
    return 0


if __name__ == "__main__":
    sys.exit(main())
