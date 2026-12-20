#!/usr/bin/env python3
"""Runs the Bone program corpus.

Every directory next to this script that contains a case.json is one case: a
Bone package plus the runs to make of it and what each run must print. A case
may depend on packages in its own subdirectories through a bone.package
manifest; a subdirectory with a manifest is not part of the case's package.

    run.py --bone build/bone            check `bone run` against the expectations
    run.py --bone build/bone --wasm     also require `bone run --wasm` and `bone
                                      test --wasm` to produce the same stdout,
                                      stderr and exit status
    run.py --bone build/bone --update   rewrite the expectations from `bone run`

case.json:

    {
      "program": "main.bone",          file or "." (the case directory); default "."
      "runs": [
        {
          "name": "positive",         unique within the case
          "command": "run",           "run" (default), "test" (`bone test`),
                                      "check" (`bone check`, the diagnostics
                                      alone) or "fmt" (`bone fmt --stdout`);
                                      the last two are made once, not in the
                                      Wasm modes
          "program": "lib.bone",       overrides the case's program for this run
          "config": {"mode": "e6"},   --config=KEY=VALUE pairs
          "args": ["3", "fixture"],   program arguments after "--", bound to the
                                      entry point's data parameters
          "json": false,              pass --diagnostic-format=json
          "max_depth": 128,           --max-depth=N
          "wasm_max_depth": 150000,   --max-depth=N in the Wasm modes instead, for a
                                      run that fails at the limit either way: the
                                      interpreter takes far more memory per call
          "max_steps": 1000,          --max-steps=N
          "max_memory": 64,           --max-memory=N (MiB)
          "wasm_max_memory": 256,     --max-memory=N in the Wasm modes only, for a
                                      run that builds more than it holds: the
                                      interpreter's budgets count what it builds
          "interpreter_only": false,  skip the Wasm comparison for this run (step
                                      limits count different units per back end)
          "dirs": {"source": "tree", "out": null},
                                      --dir=NAME=PATH for each root parameter: a
                                      fresh copy of that subdirectory of the case,
                                      or an empty directory for null, made for
                                      every execution in a new temporary directory
          "links": {"source/up": ".."},
                                      symbolic links made there after the copy,
                                      named relative to the temporary directory
          "written": {"out/a.txt": "text", "out/new": null, "out/b": false},
                                      what the run must leave there: a file with
                                      this text, a directory (null), nothing (false)
          "status": 0,                expected exit status
          "stdout": "250\\n",          expected output, when it fits on one line;
          "stderr": ""                longer output lives in <name>.stdout/.stderr
        }
      ]
    }

Programs run with this directory as the working directory and are named by
their path relative to it, so diagnostics are the same on every machine.

In the Wasm mode each program is built once (`bone build`, which runs the
Bone compiler `bone` embeds) and its `run` runs execute the module, which
reports exactly as `bone run --wasm` on the program would; a program that
does not build is run from source each time, so its runs report the build
failure. Its `test` runs run `bone test --wasm`, which builds the program's
module of tests, whose explanation of a false test must match the
interpreter's.
"""

import argparse
import concurrent.futures
import json
import os
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

ROOT = os.path.dirname(os.path.abspath(__file__))
TIMEOUT_SECONDS = 120
INLINE_LIMIT = 400


def load_cases(selected):
    cases = []
    for name in sorted(os.listdir(ROOT)):
        path = os.path.join(ROOT, name, "case.json")
        if not os.path.isfile(path) or (selected and name not in selected):
            continue
        with open(path, encoding="utf-8") as handle:
            case = json.load(handle)
        case["name"] = name
        names = [run["name"] for run in case["runs"]]
        if len(set(names)) != len(names):
            raise SystemExit(f"{name}: run names must be unique")
        cases.append(case)
    missing = set(selected) - {case["name"] for case in cases}
    if missing:
        raise SystemExit("unknown case(s): " + ", ".join(sorted(missing)))
    return cases


# Back ends a run can be compared on: the flags they add after the command.
WASM_MODES = {"wasm": ["--wasm"]}


def program_path(case, run):
    program = run.get("program", case.get("program", "."))
    return case["name"] if program == "." else f"{case['name']}/{program}"


def build(bone, path, mode, directory):
    """Builds path for mode into directory; the module's path, or None."""
    module = os.path.join(directory, path.replace("/", "_") + ".wasm")
    argv = [bone, "build", path, "-o", module]
    try:
        done = subprocess.run(argv, cwd=ROOT, stdin=subprocess.DEVNULL,
                              capture_output=True, timeout=TIMEOUT_SECONDS)
    except subprocess.TimeoutExpired:
        return None
    return module if done.returncode == 0 else None


def prepare_directories(case, run, scratch):
    """Makes the run's directories in scratch; the --dir options that grant them."""
    options = []
    for name, fixture in run.get("dirs", {}).items():
        target = os.path.join(scratch, name)
        if fixture is None:
            os.mkdir(target)
        else:
            shutil.copytree(os.path.join(ROOT, case["name"], fixture), target, symlinks=True)
        options.append(f"--dir={name}={target}")
    for link, destination in run.get("links", {}).items():
        os.symlink(destination, os.path.join(scratch, link))
    return options


def written(run, scratch):
    """What the run left at each path its "written" names."""
    found = {}
    for path in run.get("written", {}):
        full = os.path.join(scratch, path)
        if os.path.isdir(full) and not os.path.islink(full):
            found[path] = None
        elif os.path.isfile(full) and not os.path.islink(full):
            with open(full, "rb") as handle:
                found[path] = handle.read().decode("utf-8", "backslashreplace")
        else:
            found[path] = False
    return found


def command(bone, case, run, mode, module=None, directories=()):
    path = program_path(case, run)
    argv = [bone, run.get("command", "run")]
    if argv[1] == "fmt":
        argv.append("--stdout")
    if module is not None:
        path = module
    else:
        argv += WASM_MODES.get(mode, [])
    if run.get("json"):
        argv.append("--diagnostic-format=json")
    if mode in WASM_MODES and "wasm_max_depth" in run:
        argv.append(f"--max-depth={run['wasm_max_depth']}")
    elif "max_depth" in run:
        argv.append(f"--max-depth={run['max_depth']}")
    if "max_steps" in run:
        argv.append(f"--max-steps={run['max_steps']}")
    if "max_memory" in run:
        argv.append(f"--max-memory={run['max_memory']}")
    if mode in WASM_MODES and "wasm_max_memory" in run:
        argv.append(f"--max-memory={run['wasm_max_memory']}")
    argv += [f"--config={key}={value}" for key, value in run.get("config", {}).items()]
    argv += directories
    argv.append(path)
    if "args" in run:
        argv += ["--", *run["args"]]
    return argv


def execute(bone, case, run, mode=None, module=None):
    with tempfile.TemporaryDirectory(prefix="bone-run-") as scratch:
        directories = prepare_directories(case, run, scratch)
        try:
            done = subprocess.run(command(bone, case, run, mode, module, directories),
                                  cwd=ROOT, stdin=subprocess.DEVNULL, capture_output=True,
                                  timeout=TIMEOUT_SECONDS)
        except subprocess.TimeoutExpired:
            return {"status": "timeout", "stdout": "", "stderr": ""}
        outcome = {
            "status": done.returncode,
            "stdout": done.stdout.decode("utf-8", "backslashreplace"),
            "stderr": done.stderr.decode("utf-8", "backslashreplace"),
        }
        if "written" in run:
            outcome["written"] = written(run, scratch)
        return outcome


def stream_file(case, run, stream):
    return os.path.join(ROOT, case["name"], f"{run['name']}.{stream}")


def expected(case, run):
    result = {"status": run.get("status")}
    if "written" in run:
        result["written"] = run["written"]
    for stream in ("stdout", "stderr"):
        path = stream_file(case, run, stream)
        if stream in run:
            result[stream] = run[stream]
        elif os.path.isfile(path):
            with open(path, encoding="utf-8", newline="") as handle:
                result[stream] = handle.read()
        else:
            result[stream] = ""
    return result


def record(case, run, actual):
    """Stores an interpreter outcome as the run's expectation."""
    run["status"] = actual["status"]
    if "written" in actual:
        run["written"] = actual["written"]
    for stream in ("stdout", "stderr"):
        text = actual[stream]
        path = stream_file(case, run, stream)
        inline = len(text) <= INLINE_LIMIT and text.count("\n") <= 1
        if inline:
            run[stream] = text
            if os.path.exists(path):
                os.remove(path)
        else:
            run.pop(stream, None)
            with open(path, "w", encoding="utf-8", newline="") as handle:
                handle.write(text)


def save(case):
    """Writes case.json with one line per run field, so diffs stay readable."""
    def compact(value):
        return json.dumps(value, ensure_ascii=False)

    lines = ["{", f'  "program": {compact(case.get("program", "."))},', '  "runs": [']
    for index, run in enumerate(case["runs"]):
        fields = [f"      {compact(key)}: {compact(value)}" for key, value in run.items()]
        lines.append("    {")
        lines.append(",\n".join(fields))
        lines.append("    }" + ("," if index + 1 < len(case["runs"]) else ""))
    lines += ["  ]", "}"]
    path = os.path.join(ROOT, case["name"], "case.json")
    with open(path, "w", encoding="utf-8") as handle:
        handle.write("\n".join(lines) + "\n")


def describe(label, want, got):
    lines = [f"  {label}:"]
    for key in ("status", "stdout", "stderr", "written"):
        if want.get(key) != got.get(key):
            lines.append(f"    {key}: expected {want.get(key)!r}")
            lines.append(f"    {key}:      got {got.get(key)!r}")
    return "\n".join(lines)


def check_case(bone, case, modes, update, directory=None):
    """Returns a list of failure descriptions for one case."""
    failures = []
    modules = {}
    for run in case["runs"]:
        interpreted = execute(bone, case, run)
        if update:
            record(case, run, interpreted)
        else:
            want = expected(case, run)
            if want != interpreted:
                failures.append(describe(f"{run['name']} (interpreter)", want, interpreted))
        if run.get("interpreter_only") or run.get("command") in ("check", "fmt"):
            continue
        for mode in modes:
            module = None
            if run.get("command", "run") == "run" and directory is not None:
                key = (program_path(case, run), mode)
                if key not in modules:
                    modules[key] = build(bone, key[0], mode, directory)
                module = modules[key]
            compiled = execute(bone, case, run, mode, module)
            if compiled != interpreted:
                failures.append(describe(f"{run['name']} ({mode} vs interpreter)",
                                         interpreted, compiled))
    if update:
        save(case)
    return failures


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    parser.add_argument("--bone", required=True, help="path to the bone executable")
    parser.add_argument("--wasm", action="store_true",
                        help="also compare `bone run --wasm` and `bone test --wasm` with the interpreter")
    parser.add_argument("--update", action="store_true",
                        help="rewrite expectations from the interpreter's output")
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 1)
    parser.add_argument("cases", nargs="*", help="case names (default: all)")
    options = parser.parse_args()

    bone = os.path.abspath(options.bone)
    modes = ["wasm"] if options.wasm else []
    cases = load_cases(options.cases)

    failed = 0
    built = tempfile.TemporaryDirectory(prefix="bone-programs-")
    with built, concurrent.futures.ThreadPoolExecutor(max_workers=max(1, options.jobs)) as pool:
        futures = [pool.submit(check_case, bone, case, modes, options.update,
                               built.name if modes else None)
                   for case in cases]
        for case, future in zip(cases, futures):
            failures = future.result()
            if failures:
                failed += 1
                print(f"FAIL {case['name']}")
                print("\n".join(failures))

    runs = sum(len(case["runs"]) for case in cases)
    mode = " and ".join(["interpreter", *modes])
    print(f"{len(cases) - failed}/{len(cases)} cases passed ({runs} runs, {mode})")
    return 1 if failed or not cases else 0


if __name__ == "__main__":
    sys.exit(main())
