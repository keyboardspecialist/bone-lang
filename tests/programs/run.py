#!/usr/bin/env python3
"""Runs the Bone program corpus.

Every directory next to this script that contains a case.json is one case: a
Bone package plus the runs to make of it and what each run must print. A case
may depend on packages in its own subdirectories through a bone.package
manifest; a subdirectory with a manifest is not part of the case's package.

    run.py --bone build/bone            check every run against the expectations
    run.py --bone build/bone --update   rewrite the expectations from what runs
    run.py --bone build/bone_seed --seed
                                        check the seed: the cases that
                                        tests/seed-differs.txt lists may differ

case.json:

    {
      "program": "main.bone",          file or "." (the case directory); default "."
      "runs": [
        {
          "name": "positive",         unique within the case
          "command": "run",           "run" (default), "test" (`bone test`),
                                      "check" (`bone check`, the diagnostics
                                      alone) or "fmt" (`bone fmt --stdout`);
                                      the last two run on the source
          "program": "lib.bone",       overrides the case's program for this run
          "config": {"mode": "e6"},   --config=KEY=VALUE pairs
          "args": ["3", "fixture"],   program arguments after "--", bound to the
                                      entry point's data parameters
          "json": false,              pass --diagnostic-format=json
          "max_depth": 128,           --max-depth=N
          "max_steps": 16000,         --max-steps=N (units of engine fuel)
          "max_memory": 64,           --max-memory=N (MiB)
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

Each program is built once (`bone build`, which runs the Bone compiler `bone`
embeds) and its `run` runs execute the module, which reports exactly as `bone
run` on the program would; a program that does not build is run from source
each time, so its runs report the build failure. Its `test` runs run `bone
test`, which builds the program's module of tests.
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

import seed_differs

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


def program_path(case, run):
    program = run.get("program", case.get("program", "."))
    return case["name"] if program == "." else f"{case['name']}/{program}"


def build(bone, path, directory):
    """Builds path into directory; the module's path, or None."""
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


def command(bone, case, run, module=None, directories=()):
    path = program_path(case, run)
    argv = [bone, run.get("command", "run")]
    if argv[1] == "fmt":
        argv.append("--stdout")
    if module is not None:
        path = module
    if run.get("json"):
        argv.append("--diagnostic-format=json")
    if "max_depth" in run:
        argv.append(f"--max-depth={run['max_depth']}")
    if "max_steps" in run:
        argv.append(f"--max-steps={run['max_steps']}")
    if "max_memory" in run:
        argv.append(f"--max-memory={run['max_memory']}")
    argv += [f"--config={key}={value}" for key, value in run.get("config", {}).items()]
    argv += directories
    argv.append(path)
    if "args" in run:
        argv += ["--", *run["args"]]
    return argv


def execute(bone, case, run, module=None):
    with tempfile.TemporaryDirectory(prefix="bone-run-") as scratch:
        directories = prepare_directories(case, run, scratch)
        try:
            done = subprocess.run(command(bone, case, run, module, directories),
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
    """Stores an outcome as the run's expectation."""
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


def check_case(bone, case, update, directory):
    """Returns a list of failure descriptions for one case."""
    failures = []
    modules = {}
    for run in case["runs"]:
        module = None
        if run.get("command", "run") == "run":
            path = program_path(case, run)
            if path not in modules:
                modules[path] = build(bone, path, directory)
            module = modules[path]
        actual = execute(bone, case, run, module)
        if update:
            record(case, run, actual)
        else:
            want = expected(case, run)
            if want != actual:
                failures.append(describe(run["name"], want, actual))
    if update:
        save(case)
    return failures


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    parser.add_argument("--bone", required=True, help="path to the bone executable")
    parser.add_argument("--update", action="store_true",
                        help="rewrite expectations from what the runs print")
    parser.add_argument("--seed", action="store_true",
                        help="bone is bone_seed: allow the differences tests/seed-differs.txt lists")
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 1)
    parser.add_argument("cases", nargs="*", help="case names (default: all)")
    options = parser.parse_args()
    if options.seed and (options.update or options.cases):
        parser.error("--seed checks every case and updates none")

    bone = os.path.abspath(options.bone)
    cases = load_cases(options.cases)

    failed = {}
    built = tempfile.TemporaryDirectory(prefix="bone-programs-")
    with built, concurrent.futures.ThreadPoolExecutor(max_workers=max(1, options.jobs)) as pool:
        futures = [pool.submit(check_case, bone, case, options.update, built.name)
                   for case in cases]
        for case, future in zip(cases, futures):
            failures = future.result()
            if failures:
                failed[case["name"]] = failures
    if options.seed:
        seed_differs.judge("programs", sorted(failed))
        on_purpose = seed_differs.read("programs") & set(failed)
        print(f"{len(on_purpose)} cases differ on purpose")
        failed = {name: failures for name, failures in failed.items() if name not in on_purpose}
    for name, failures in failed.items():
        print(f"FAIL {name}")
        print("\n".join(failures))

    runs = sum(len(case["runs"]) for case in cases)
    print(f"{len(cases) - len(failed)}/{len(cases)} cases passed ({runs} runs)")
    if options.seed and failed:
        print("the seed and the compiler differ; when that is meant, say why in tests/seed-differs.txt")
    return 1 if failed or not cases else 0


if __name__ == "__main__":
    sys.exit(main())
