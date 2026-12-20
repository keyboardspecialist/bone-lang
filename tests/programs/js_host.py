#!/usr/bin/env python3
"""Runs corpus programs' built modules through the JavaScript host shim.

    js_host.py --bone build/bone --node node [--builder build/compiler.wasm]

Each selected run's program is built with `bone build`, or with the Bone
compiler's back end when --builder names the compiler module, run under Node by
js_host.mjs through host/bone.mjs, and must exit, print and fail as the run's
expectation in case.json says `bone run` does. A rejected argument is compared
without the argument text `bone run` quotes, since the shim is given JavaScript
values rather than text. A run with directory roots runs twice, with the roots
as Node paths and as Maps (written back to the directories afterwards), unless
it makes symbolic links, which a Map cannot hold. The account example's runner
must also succeed.
"""

import argparse
import json
import os
import re
import subprocess
import sys
import tempfile

import run

ROOT = run.ROOT
REPOSITORY = os.path.dirname(os.path.dirname(ROOT))

# Cases whose runs are all checked, and cases of which only the named runs are
# (the others are written Bone values whose parsing the shim does not do).
WHOLE = ["arith_add", "capability_inputs", "capability_failure_after_output",
         "capability_host_text_values", "cli_configuration", "cli_exit_negative",
         "error_console_write", "error_console_then_panic", "exit_status_tool", "cli_exit_42",
         "cli_exit_256", "cli_unit", "memory_text_churn", "memory_list_churn",
         "memory_map_remove_churn", "memory_recover_churn", "memory_loop_rebinding",
         "text_append_in_field", "memory_last_use",
         "files_read_text", "files_unhandled_not_found",
         "files_entries_sorted", "files_kind_exists", "files_write_read_back",
         "files_create_directory", "files_invalid_path", "files_symbolic_link_refused",
         "files_two_roots_by_name", "files_wrapper_propagates", "files_text_not_validated",
         "files_bytes_round_trip", "files_subdirectory", "files_read_only_view",
         "text_rendered_controls",
         "files_read_only_root", "example_word_count", "example_json"]
SOME = {
    "entry_arguments": [
        "every_kind", "other_forms", "unicode_text", "payload_free_variant", "rest_three",
        "refinement_lowest", "refinement_rejected", "refinement_rejected_zero", "too_few",
        "none", "missing_field", "unknown_field", "unknown_variant", "int_min", "int_max",
        "int_leading_zeros", "int_negative_zero", "int_two_values"],
    "entry_refined_arguments": [
        "holds", "fields_in_declaration_order", "parameters_in_order", "refined_record_rejected",
        "representation_before_value", "map_value_rejected", "generic_field_predicate_fails",
        "generic_field_rejected", "rest_items_in_order"],
    "bytes_entry_argument": ["hexadecimal", "decimal_and_empty_spacing", "empty"],
}
QUOTED_ARGUMENT = re.compile(r"^(bone: argument \d+) \('.*'\)( for ')", re.MULTILINE)


def node_command(node):
    version = subprocess.run([node, "--version"], capture_output=True, text=True).stdout
    major = int(version.lstrip("v").split(".")[0])
    flags = ["--no-warnings"]
    if major < 16:
        flags += ["--experimental-modules", "--experimental-wasm-bigint"]
    return [node, *flags]


def selected(case, run_):
    if run_.get("json") or run_.get("command", "run") != "run" or run_.get("interpreter_only") \
            or "max_steps" in run_ or "max_depth" in run_ or "max_memory" in run_:
        return False
    return case["name"] in WHOLE or run_["name"] in SOME.get(case["name"], [])


def execute(node, module, case, run_, form):
    with tempfile.TemporaryDirectory(prefix="bone-js-run-") as scratch:
        directories = {}
        for option in run.prepare_directories(case, run_, scratch):
            name, path = option[len("--dir="):].split("=", 1)
            directories[name] = path
        spec = {"key": f"{case['name']}/{run_['name']}", "args": run_.get("args", []),
                "config": run_.get("config", {}), "dirs": directories, "roots": form}
        done = subprocess.run([*node, os.path.join(ROOT, "js_host.mjs"), module,
                               json.dumps(spec)], cwd=ROOT, capture_output=True,
                              timeout=run.TIMEOUT_SECONDS)
        got = {"status": done.returncode,
               "stdout": done.stdout.decode("utf-8", "backslashreplace"),
               "stderr": done.stderr.decode("utf-8", "backslashreplace")}
        if "written" in run_:
            got["written"] = run.written(run_, scratch)
        return got


def build_all(bone, compiler, cases, directory):
    """The module of each selected run's program, or None where it does not
    build: with `bone build`, or with the compiler module in one launch."""
    paths = []
    for case in cases:
        for run_ in case["runs"]:
            path = run.program_path(case, run_)
            if selected(case, run_) and path not in paths:
                paths.append(path)
    if compiler is None:
        return {path: run.build(bone, path, "wasm", directory) for path in paths}
    # Built from this directory, as `bone build` builds them here, so that
    # the description names the same files; the others from the repository.
    inside = [path for path in paths if not os.path.normpath(path).startswith("..")]
    outside = [path for path in paths if path not in inside]
    modules = {}
    for group, root in ((inside, ROOT), (outside, REPOSITORY)):
        if not group:
            continue
        verdicts = run.build_in_bone(bone, compiler, group, directory, root=root)
        for path in group:
            name = os.path.normpath(os.path.relpath(os.path.join(ROOT, path), root))
            modules[path] = os.path.join(directory, name.replace("/", "_") + ".wasm") \
                if verdicts.get(name, ("missing",))[0] == "built" else None
    return modules


def check(node, bone, compiler, directory):
    failures = []
    count = 0
    cases = run.load_cases(WHOLE + list(SOME))
    modules = build_all(bone, compiler, cases, directory)
    for case in cases:
        for run_ in case["runs"]:
            if not selected(case, run_):
                continue
            count += 1
            path = run.program_path(case, run_)
            module = modules[path]
            if module is None:
                failures.append(f"{case['name']}/{run_['name']}: {path} does not build")
                continue
            want = run.expected(case, run_)
            want["stderr"] = QUOTED_ARGUMENT.sub(r"\1\2", want["stderr"])
            forms = ["paths", "maps"] if "dirs" in run_ and "links" not in run_ else ["paths"]
            for form in forms:
                if form == "maps":
                    count += 1
                got = execute(node, module, case, run_, form)
                if got != want:
                    failures.append(run.describe(
                        f"{case['name']}/{run_['name']} (JavaScript host, {form})", want, got))

    example = os.path.join(REPOSITORY, "examples", "wasm_account")
    if compiler is None:
        module = os.path.join(directory, "account.wasm")
        built = subprocess.run([bone, "build", example, "-o", module], capture_output=True)
    else:
        verdict = run.build_in_bone(bone, compiler, [example], directory)
        module = os.path.join(directory, run.module_name(example))
        built = subprocess.CompletedProcess([], 0 if verdict.get(run.from_repository(example), ("missing",))[0]
                                            == "built" else 1, b"", b"examples/wasm_account does not build\n")
    done = subprocess.run([*node, os.path.join(example, "run.mjs"), module],
                          capture_output=True) if built.returncode == 0 else built
    if done.returncode != 0:
        failures.append("examples/wasm_account: " + done.stderr.decode("utf-8", "backslashreplace"))
    return count, failures


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    parser.add_argument("--bone", required=True, help="path to a Wasm-enabled bone executable")
    parser.add_argument("--node", required=True, help="path to node")
    parser.add_argument("--builder", metavar="COMPILER_WASM",
                        help="build the programs with this module of the Bone compiler instead of `bone build`")
    options = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="bone-js-host-") as directory:
        count, failures = check(node_command(options.node), os.path.abspath(options.bone),
                                os.path.abspath(options.builder) if options.builder else None, directory)
    for failure in failures:
        print(failure)
    print(f"{count + 1 - len(failures)}/{count + 1} runs passed through the JavaScript host")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
