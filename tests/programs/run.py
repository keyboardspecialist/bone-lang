#!/usr/bin/env python3
"""Runs the Bone program corpus.

Every directory next to this script that contains a case.json is one case: a
Bone package plus the runs to make of it and what each run must print. A case
may depend on packages in its own subdirectories through a bone.package
manifest; a subdirectory with a manifest is not part of the case's package.

    run.py --bone build/bone            check `bone run` against the expectations
    run.py --bone build/bone --wasm     also require `bone run --wasm` to produce
                                      the same stdout, stderr and exit status
    run.py --bone build/bone --wasm-optimized
                                      the same for `bone run --wasm -O` (both
                                      flags together check both modules)
    run.py --bone build/bone --update   rewrite the expectations from `bone run`
    run.py --bone build/bone --builder build/compiler.wasm
                                      build each program with the Bone compiler's
                                      back end and compare it with the C back end

case.json:

    {
      "program": "main.bone",          file or "." (the case directory); default "."
      "runs": [
        {
          "name": "positive",         unique within the case
          "command": "run",           "run" (default) or "test" (`bone test`)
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

In the Wasm modes each program is built once per mode (`bone build`, with -O
for the optimized mode) and its `run` runs execute the module, which reports
exactly as `bone run --wasm` on the program would; a program that does not
build is run from source each time, so its runs report the build failure.

In the builder mode each program is built once with the Bone compiler's back
end (compiler/, run as a module with `--build`, many programs to a launch)
and once with `bone build`. The two modules' `bone` sections must agree byte
for byte apart from the frame size, and every `run` run of the program must
report the same with either module. A program the Bone compiler rejects must
not build with `bone build` either. bone-backend-unsupported.txt lists the
cases the Bone back end cannot compile yet: each must be reported
unsupported, and a listed case that builds fails the run until it is removed
from the list, so the list can only shrink. With --node, the programs of
`test` runs are also built as modules of tests (`--build-tests`), each test
is called under Node (test_explanation.mjs), and its status and the module's
explanation of a false test (the Text in `bone_test_explanation`: the false
conjunct's file offset, line and column, then its source on one line, and
for a comparison its operator and both operands rendered, one per line) must
match what `bone test` reports in the interpreter.

wasm-unsupported.txt lists the cases the Wasm backend cannot compile yet. Each
must be rejected with BONE-WASM-001; a listed case that now works fails the run
until it is removed from the list, so the list can only shrink.
"""

import argparse
import concurrent.futures
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import bone_runs  # noqa: E402
import compiler_description  # noqa: E402

ROOT = os.path.dirname(os.path.abspath(__file__))
UNSUPPORTED_LIST = os.path.join(ROOT, "wasm-unsupported.txt")
UNSUPPORTED_CODE = "BONE-WASM-001"
BUILDER_UNSUPPORTED_LIST = os.path.join(ROOT, "bone-backend-unsupported.txt")
REPOSITORY = os.path.dirname(os.path.dirname(ROOT))
PRELUDE = os.path.join(REPOSITORY, "src")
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


def load_unsupported(listing=UNSUPPORTED_LIST):
    if not os.path.isfile(listing):
        return set()
    with open(listing, encoding="utf-8") as handle:
        lines = (line.split("#", 1)[0].strip() for line in handle)
        return {line for line in lines if line}


# Back ends a run can be compared on: the flags they add after the command.
WASM_MODES = {"wasm": ["--wasm"], "wasm -O": ["--wasm", "-O"]}


def program_path(case, run):
    program = run.get("program", case.get("program", "."))
    return case["name"] if program == "." else f"{case['name']}/{program}"


def build(bone, path, mode, directory):
    """Builds path for mode into directory; the module's path, or None."""
    module = os.path.join(directory, path.replace("/", "_") + ".wasm")
    argv = [bone, "build", *(["-O"] if mode == "wasm -O" else []), path, "-o", module]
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


def rejected_as_unsupported(outcome):
    return outcome["status"] == 1 and (
        UNSUPPORTED_CODE in outcome["stderr"] or UNSUPPORTED_CODE in outcome["stdout"])


def check_case(bone, case, modes, unsupported, update, directory=None):
    """Returns a list of failure descriptions for one case."""
    failures = []
    rejected = 0
    modules = {}
    for run in case["runs"]:
        interpreted = execute(bone, case, run)
        if update:
            record(case, run, interpreted)
        else:
            want = expected(case, run)
            if want != interpreted:
                failures.append(describe(f"{run['name']} (interpreter)", want, interpreted))
        if run.get("interpreter_only"):
            continue
        for mode in modes:
            module = None
            if run.get("command", "run") == "run" and directory is not None:
                key = (program_path(case, run), mode)
                if key not in modules:
                    modules[key] = build(bone, key[0], mode, directory)
                module = modules[key]
            compiled = execute(bone, case, run, mode, module)
            if compiled == interpreted:
                continue
            if unsupported and rejected_as_unsupported(compiled):
                rejected += 1
            else:
                failures.append(describe(f"{run['name']} ({mode} vs interpreter)",
                                         interpreted, compiled))
    if modes and unsupported and rejected == 0 and not failures:
        failures.append("  listed in wasm-unsupported.txt but every run now matches the "
                        "interpreter; remove it from the list")
    if update:
        save(case)
    return failures


# The builder mode.

def from_repository(path):
    """A program's path from the repository's root, where the builder mode
    builds it: some programs lie outside this directory."""
    return os.path.normpath(os.path.relpath(os.path.join(ROOT, path), REPOSITORY))


def builder_programs(case):
    """The programs of a case's `run` runs that also run on a Wasm back end."""
    found = []
    for run in case["runs"]:
        if run.get("command", "run") == "run" and not run.get("interpreter_only"):
            path = program_path(case, run)
            if path not in found:
                found.append(path)
    return found


def builder_test_programs(case):
    """The programs of a case's `test` runs."""
    found = []
    for run in case["runs"]:
        if run.get("command", "run") == "test" and not run.get("interpreter_only"):
            path = program_path(case, run)
            if path not in found:
                found.append(path)
    return found


def module_name(path):
    """The file the Bone compiler writes a program's module to (module_file
    in compiler/wasm_build.bone)."""
    return from_repository(path).replace("/", "_") + ".wasm"


def build_in_bone(bone, compiler, paths, directory, what="--build", root=REPOSITORY):
    """Builds paths with the Bone compiler's back end into directory (as
    modules of tests with what="--build-tests"), reading the sources below
    root; for each path from root its verdict, "built", "rejected" or "unsupported", and the lines
    that follow it."""
    within = (lambda path: os.path.normpath(os.path.relpath(os.path.join(ROOT, path), root)))
    output = bone_runs.run([bone, "run", compiler, "--dir=source=" + root, "--dir=prelude=" + PRELUDE,
                            "--dir=out=" + directory, "--", what, *map(within, paths)])
    lines = output.decode("utf-8", "backslashreplace").splitlines()
    found = {}
    at = 0
    while at < len(lines):
        _, path, verdict, count = lines[at].split(" ", 3)
        at += 1
        found[path] = (verdict, lines[at:at + int(count)] if verdict != "built" else [])
        if verdict != "built":
            at += int(count)
    return found


def build_in_c(bone, path, directory):
    """Builds path with `bone build` into directory; the module's path, or None."""
    module = os.path.join(directory, module_name(path))
    done = subprocess.run([bone, "build", from_repository(path), "-o", module], cwd=REPOSITORY, stdin=subprocess.DEVNULL,
                          capture_output=True, timeout=TIMEOUT_SECONDS)
    return module if done.returncode == 0 else None


def section(module):
    with open(module, "rb") as handle:
        payload = compiler_description.custom_section(handle.read())
    return None if payload is None else compiler_description.masked(payload)


def check_built(bone, case, path, verdict, c_module, bone_module):
    """The failures of one program the Bone compiler built or rejected."""
    kind, lines = verdict
    if kind == "rejected":
        if c_module is not None:
            return [f"  {path}: the Bone compiler rejects it ({'; '.join(lines)}) but bone build builds it"]
        return []
    if c_module is None:
        return [f"  {path}: the Bone compiler builds it but bone build does not"]
    failures = []
    if section(c_module) != section(bone_module):
        failures.append(f"  {path}: the bone section differs from bone build's beyond the frame size")
    for run in case["runs"]:
        if run.get("command", "run") != "run" or run.get("interpreter_only") or program_path(case, run) != path:
            continue
        in_c = execute(bone, case, run, "wasm", c_module)
        in_bone = execute(bone, case, run, "wasm", bone_module)
        if in_c != in_bone:
            failures.append(describe(f"{run['name']} (Bone back end vs C back end)", in_c, in_bone))
    return failures


FALSE_LINE = re.compile(r"^FAIL .* \((.*)\): (\d+):(\d+) is false: (.*)$")


def interpreted_tests(bone, path):
    """What `bone test` reports for path in the interpreter: the tests of
    its JSON report, each with the source of its false conjunct from the
    human report; or None when it reports no tests."""
    done = subprocess.run([bone, "test", "--diagnostic-format=json", path], cwd=ROOT, stdin=subprocess.DEVNULL,
                          capture_output=True, timeout=TIMEOUT_SECONDS)
    try:
        report = json.loads(done.stdout)
    except ValueError:
        return None
    if report.get("schema") != "bone.test-results":
        return None
    human = subprocess.run([bone, "test", path], cwd=ROOT, stdin=subprocess.DEVNULL,
                           capture_output=True, timeout=TIMEOUT_SECONDS)
    sources = [match.group(4) for match in map(FALSE_LINE.match,
                                               human.stdout.decode("utf-8", "replace").splitlines()) if match]
    tests = report["tests"]
    for test in tests:
        if test.get("conjunct"):
            test["conjunct"]["source"] = sources.pop(0) if sources else None
    return tests


def explanation_of(test):
    """The explanation a module of tests must give for the interpreter's
    report of one test."""
    conjunct = test.get("conjunct")
    if test["status"] != "false" or not conjunct:
        return ""
    lines = [f"{conjunct['offset']} {conjunct['line']} {conjunct['column']}", conjunct["source"]]
    if "operator" in conjunct:
        lines += [conjunct["operator"], conjunct["left"], conjunct["right"]]
    return "\n".join(lines)


def check_tests_built(bone, node, path, verdict, module):
    """The failures of one program's module of tests."""
    kind, lines = verdict
    tests = interpreted_tests(bone, path)
    if kind == "rejected":
        if tests is not None:
            return [f"  {path}: the Bone compiler rejects its tests ({'; '.join(lines)}) but bone test runs them"]
        return []
    if tests is None:
        return [f"  {path}: the Bone compiler builds its tests but bone test does not run them"]
    done = subprocess.run([*node, os.path.join(ROOT, "test_explanation.mjs"), module], cwd=ROOT,
                          stdin=subprocess.DEVNULL, capture_output=True, timeout=TIMEOUT_SECONDS)
    if done.returncode != 0:
        return [f"  {path}: its module of tests does not run: {done.stderr.decode('utf-8', 'replace')[-2000:]}"]
    results = json.loads(done.stdout)
    if len(results) != len(tests):
        return [f"  {path}: {len(results)} tests in its module of tests, {len(tests)} in bone test"]
    failures = []
    for test, result in zip(tests, results):
        if test["status"] != result["status"]:
            failures.append(f"  {path}: test {test['label']}: {result['status']} in its module, "
                            f"{test['status']} in bone test")
            continue
        want = explanation_of(test)
        if result["explanation"] != want:
            failures.append(describe(f"{path}: the explanation of test {test['label']}", want,
                                     result["explanation"]))
    return failures


def check_builder(bone, compiler, cases, jobs, node=None):
    """Runs the builder mode; the exit status."""
    unsupported = load_unsupported(BUILDER_UNSUPPORTED_LIST)
    stale = unsupported - {case["name"] for case in load_cases([])}
    if stale:
        raise SystemExit("bone-backend-unsupported.txt names unknown case(s): " + ", ".join(sorted(stale)))
    programs = {case["name"]: builder_programs(case) for case in cases}
    paths = [path for case in cases for path in programs[case["name"]]]
    test_programs = {case["name"]: builder_test_programs(case) if node else [] for case in cases}
    test_paths = sorted({path for case in cases for path in test_programs[case["name"]]})
    with tempfile.TemporaryDirectory(prefix="bone-builder-") as scratch:
        in_c_dir = os.path.join(scratch, "c")
        in_bone_dir = os.path.join(scratch, "bone")
        tests_dir = os.path.join(scratch, "tests")
        os.mkdir(in_c_dir)
        os.mkdir(in_bone_dir)
        os.mkdir(tests_dir)
        # Enough launches of the Bone compiler to keep every worker busy.
        limit = max(1, min(bone_runs.LIMIT, (len(paths) + jobs - 1) // max(1, jobs)))
        with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, jobs)) as pool:
            c_futures = {path: pool.submit(build_in_c, bone, path, in_c_dir) for path in paths}
            bone_futures = [pool.submit(build_in_bone, bone, compiler, batch, in_bone_dir)
                            for batch in bone_runs.batches(ROOT, paths, limit)]
            test_futures = [pool.submit(build_in_bone, bone, compiler, batch, tests_dir, "--build-tests")
                            for batch in bone_runs.batches(ROOT, test_paths, limit)]
            built = {}
            for future in bone_futures:
                built.update(future.result())
            verdicts = {path: built[from_repository(path)] for path in paths if from_repository(path) in built}
            built_tests = {}
            for future in test_futures:
                built_tests.update(future.result())
            test_verdicts = {path: built_tests[from_repository(path)] for path in test_paths
                             if from_repository(path) in built_tests}
            test_checks = {path: pool.submit(check_tests_built, bone, node, path, verdict,
                                             os.path.join(tests_dir, module_name(path)))
                           for path, verdict in test_verdicts.items() if verdict[0] in ("built", "rejected")}
            c_modules = {path: future.result() for path, future in c_futures.items()}

            checks = {}
            for case in cases:
                for path in programs[case["name"]]:
                    if verdicts.get(path, ("missing",))[0] in ("built", "rejected"):
                        module = os.path.join(in_bone_dir, module_name(path))
                        checks[path] = pool.submit(check_built, bone, case, path, verdicts[path],
                                                   c_modules[path], module)
            agreed = 0
            both_rejected = 0
            missing = 0
            listed = 0
            failed = 0
            for case in cases:
                name = case["name"]
                failures = []
                found = [verdicts.get(path, ("missing", [])) for path in programs[name]]
                found += [test_verdicts.get(path, ("missing", [])) for path in test_programs[name]]
                if not programs[name] and not test_programs[name]:
                    missing += 1
                    if name in unsupported:
                        failures.append("  listed in bone-backend-unsupported.txt but has no run to build")
                elif any(kind == "unsupported" for kind, _ in found):
                    if name in unsupported:
                        listed += 1
                    else:
                        for path, kind, lines in [(path, *verdicts.get(path, ("missing", [])))
                                                  for path in programs[name]] + \
                                [(path + " (tests)", *test_verdicts.get(path, ("missing", [])))
                                 for path in test_programs[name]]:
                            if kind == "unsupported":
                                failures.append(f"  {path}: not supported by the Bone back end:")
                                failures += [f"    {line}" for line in lines]
                else:
                    for path in programs[name]:
                        if path not in checks:
                            failures.append(f"  {path}: the Bone compiler reported nothing")
                        else:
                            failures += checks[path].result()
                    for path in test_programs[name]:
                        if path not in test_checks:
                            failures.append(f"  {path}: the Bone compiler reported nothing on its tests")
                        else:
                            failures += test_checks[path].result()
                    if name in unsupported and not failures:
                        failures.append("  listed in bone-backend-unsupported.txt but the Bone back end "
                                        "builds it; remove it from the list")
                    if not failures:
                        agreed += 1
                        if all(kind == "rejected" for kind, _ in found):
                            both_rejected += 1
                if failures:
                    failed += 1
                    print(f"FAIL {name}")
                    print("\n".join(failures))
    print(f"{len(cases) - failed}/{len(cases)} cases passed (Bone back end vs C back end): "
          f"{agreed} agree ({both_rejected} rejected by both), {listed} listed as unsupported, {missing} with no run to build")
    return 1 if failed or not cases else 0


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    parser.add_argument("--bone", required=True, help="path to the bone executable")
    parser.add_argument("--wasm", action="store_true",
                        help="also compare `bone run --wasm` with the interpreter")
    parser.add_argument("--wasm-optimized", action="store_true",
                        help="also compare `bone run --wasm -O` with the interpreter")
    parser.add_argument("--update", action="store_true",
                        help="rewrite expectations from the interpreter's output")
    parser.add_argument("--builder", metavar="COMPILER_WASM",
                        help="build each program with this module of the Bone compiler and "
                             "compare it with the C back end, instead of the interpreter runs")
    parser.add_argument("--node", help="with --builder, also check modules of tests under this node")
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 1)
    parser.add_argument("cases", nargs="*", help="case names (default: all)")
    options = parser.parse_args()

    bone = os.path.abspath(options.bone)
    if options.builder:
        node = [options.node, "--no-warnings"] if options.node else None
        return check_builder(bone, os.path.abspath(options.builder), load_cases(options.cases), options.jobs, node)
    modes = [mode for mode, wanted in (("wasm", options.wasm),
                                       ("wasm -O", options.wasm_optimized)) if wanted]
    cases = load_cases(options.cases)
    unsupported = load_unsupported()
    stale = unsupported - {case["name"] for case in load_cases([])}
    if stale:
        raise SystemExit("wasm-unsupported.txt names unknown case(s): "
                         + ", ".join(sorted(stale)))

    failed = 0
    built = tempfile.TemporaryDirectory(prefix="bone-programs-")
    with built, concurrent.futures.ThreadPoolExecutor(max_workers=max(1, options.jobs)) as pool:
        futures = [pool.submit(check_case, bone, case, modes,
                               case["name"] in unsupported, options.update,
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
    listed = sum(1 for case in cases if case["name"] in unsupported)
    summary = f"{len(cases) - failed}/{len(cases)} cases passed ({runs} runs, {mode})"
    if modes:
        summary += f"; {listed} listed as unsupported by the Wasm backend"
    print(summary)
    return 1 if failed or not cases else 0


if __name__ == "__main__":
    sys.exit(main())
