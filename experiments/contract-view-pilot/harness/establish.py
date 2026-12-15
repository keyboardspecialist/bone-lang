#!/usr/bin/env python3
"""Establishes and records the ground truth by running the tool chain.

    establish.py [--bone PATH] [--wasm-bone PATH] [--package NAME ...]

For every package it writes, under ground_truth/<package>/:

- package_evidence.txt: `bone check`, `bone fmt --check`, visible and hidden
  tests, a sample `bone run` (and the same under --wasm when --wasm-bone is
  given), and `bone contracts --stats`;
- probes/<question>/output.txt: the output of the probe that establishes each
  comprehension answer, and comprehension_evidence.json, which records for
  every question which option the probe showed to hold;
- reviews/<id>/{check,visible,hidden,delta}.txt and result.json: the
  outcome of `bone check`, the visible tests and the hidden tests on the
  changed package, and its `bone diff` report;
- maintenance/<id>/evidence.txt and result.json: the hidden task tests fail
  on the unchanged package, pass on the reference solution, and the
  reference patch applies cleanly and gives the same package.

It exits with status 1 when any recorded answer disagrees with what was run.
"""

import argparse
import json
import re
import shutil
import sys
import tempfile
from pathlib import Path

import bonepilot


def section(title, body):
    return "== " + title + "\n" + (body.rstrip() + "\n" if body.strip() else "(no output)\n") + "\n"


def run_program(bone, package, args, config, wasm=False):
    argv = [bone, "run"] + (["--wasm"] if wasm else []) + ["--config=" + c for c in config] + ["."]
    if args:
        argv += ["--"] + list(args)
    status, out, err = bonepilot.run(argv, cwd=package)
    return status, out, err


def view_chunks(view):
    """Splits a `--targets` contract view into (kind, target, text) chunks."""
    chunks = []
    current = None
    for line in view.splitlines():
        match = re.match(r"^// (\S+) (.+?)  sem:1:", line)
        if match:
            current = [match.group(1), match.group(2), []]
            chunks.append(current)
        elif line.startswith("module "):
            current = None
        elif current is not None:
            current[2].append(line)
    return [(kind, target, "\n".join(lines)) for kind, target, lines in chunks]


def establish_package(bone, wasm_bone, name, problems):
    truth = bonepilot.truth_dir(name)
    package = bonepilot.package_dir(name)
    meta = bonepilot.read_json(truth / "package.json")
    report = []
    checked = bonepilot.check(bone, package)
    report.append(section("bone check", checked["output"]))
    status, out, err = bonepilot.run([bone, "fmt", "--check", "."], cwd=package)
    report.append(section("bone fmt --check (status %d)" % status, out + err))
    if not checked["ok"] or status != 0:
        problems.append(name + ": package does not check or is not formatted")
    for hidden_name in [bonepilot.HIDDEN_TESTS]:
        status, out, err = bonepilot.run([sys.executable, str(Path(__file__).with_name("run_hidden.py")), name, "--bone", bone])
        outcome = json.loads(out)
        report.append(section("visible and hidden tests (run_hidden.py %s)" % name, json.dumps({k: outcome[k] for k in ("visible", "hidden", "all_ok")}, indent=2)))
        if not outcome["all_ok"]:
            problems.append(name + ": visible or hidden tests fail on the package")
    status, out, err = bonepilot.run([bone, "contracts", "--stats", "."], cwd=package)
    report.append(section("bone contracts --stats", err))
    status, out, err = bonepilot.run([bone, "contracts", "--all", "--targets", "--stats", "."], cwd=package)
    report.append(section("bone contracts --all --targets --stats", err))
    sample = meta["sample_run"]
    status, out, err = run_program(bone, package, sample["args"], sample.get("config", []))
    report.append(section("bone run %s -- %s (status %d)" % (" ".join("--config=" + c for c in sample.get("config", [])), " ".join(sample["args"]), status), out + err))
    if status != 0:
        problems.append(name + ": sample run failed")
    if wasm_bone:
        wstatus, wout, werr = run_program(wasm_bone, package, sample["args"], sample.get("config", []), wasm=True)
        same = (wstatus, wout, werr) == (status, out, err)
        report.append(section("bone run --wasm, same as the interpreter: %s" % same, wout + werr))
        if not same:
            problems.append(name + ": --wasm run differs")
        tstatus, tout, terr = bonepilot.run([wasm_bone, "test", "--wasm", "."], cwd=package)
        report.append(section("bone test --wasm (status %d)" % tstatus, (tout + terr).splitlines()[-1] if (tout + terr).strip() else ""))
    lines = {}
    for path in bonepilot.bone_sources(package):
        lines[str(path)] = len((package / path).read_text().splitlines())
    report.append(section("lines", json.dumps(lines, indent=2) + "\ntotal %d, of which visible tests %d" % (sum(lines.values()), lines.get(bonepilot.VISIBLE_TESTS, 0))))
    bonepilot.write_text(truth / "package_evidence.txt", "".join(report))


def establish_comprehension(bone, name, problems):
    truth = bonepilot.truth_dir(name)
    package = bonepilot.package_dir(name)
    answers = bonepilot.read_json(truth / "comprehension.json")["answers"]
    questions = {q["id"]: q for q in bonepilot.read_json(bonepilot.tasks_dir(name) / "comprehension.json")["questions"]}
    view = bonepilot.contracts_view(bone, package)
    plain_view = bonepilot.run([bone, "contracts", "--all", "."], cwd=package)[1]
    evidence = []
    for answer in answers:
        qid = answer["id"]
        probe = answer["probe"]
        out_dir = truth / "probes" / qid
        holding = []
        output = ""
        command = ""
        if probe["kind"] == "tests":
            scratch = Path(tempfile.mkdtemp(prefix="bonepilot-probe-"))
            try:
                work = bonepilot.copy_package(package, scratch / "pkg")
                shutil.copyfile(truth / probe["file"], work / ("probe_" + qid + ".bone"))
                command = "bone test . (in a scratch copy of packages/%s with %s added as probe_%s.bone)" % (name, probe["file"], qid)
                checked = bonepilot.check(bone, work)
                if not checked["ok"]:
                    problems.append("%s %s: probe does not check: %s" % (name, qid, checked["output"]))
                status, text = bonepilot.test_text(bone, work)
                tested = bonepilot.test(bone, work)
            finally:
                shutil.rmtree(scratch, ignore_errors=True)
            output = text
            expect = probe.get("expect", {})
            for letter in "ABCD":
                label = "option " + letter
                found = [r for r in tested["results"] if r["label"] == label and r["file"] == "probe_" + qid + ".bone"]
                if len(found) != 1:
                    problems.append("%s %s: probe has no test %r" % (name, qid, label))
                    continue
                result = found[0]
                if letter in expect:
                    holds = result["status"] != "passed" and result["status"] != "false" and expect[letter] in (result["message"] or "")
                else:
                    holds = result["status"] == "passed"
                if holds:
                    holding.append(letter)
        elif probe["kind"] == "run":
            status, out, err = run_program(bone, package, probe["args"], probe.get("config", []))
            command = "bone run %s. -- %s" % ("".join("--config=" + c + " " for c in probe.get("config", [])), " ".join(probe["args"]))
            output = "exit status %d\n-- stdout\n%s-- stderr\n%s" % (status, out, err)
            stdout_lines = out.splitlines()
            observed = {
                "exit": str(status),
                "first_line": stdout_lines[0] if stdout_lines else "",
                "last_line": stdout_lines[-1] if stdout_lines else "",
            }[probe["observe"]]
            output += "-- observed %s: %s\n" % (probe["observe"], observed)
            holding = [letter for letter in "ABCD" if probe["values"][letter] == observed]
        elif probe["kind"] == "contracts":
            command = "bone contracts --all --targets . (functions whose effects mention %s<)" % probe["effect"]
            found = sorted(target for kind, target, text in view_chunks(view) if kind == "function" and (probe["effect"] + "<") in text)
            output = "functions with %s in their effects row: %s\n" % (probe["effect"], ", ".join(found) or "(none)")
            holding = [letter for letter in "ABCD" if sorted(probe["values"][letter]) == found]
        else:
            problems.append("%s %s: unknown probe kind" % (name, qid))
        bonepilot.write_text(out_dir / "output.txt", "$ " + command + "\n" + output)
        quotes_ok = None
        if answer["kind"] == "contract":
            missing = [q for q in answer.get("view_quotes", []) if q not in plain_view]
            quotes_ok = not missing
            if missing:
                problems.append("%s %s: quoted contract text not in the view: %r" % (name, qid, missing))
        ok = holding == [answer["correct"]]
        if not ok:
            problems.append("%s %s: probe shows %s to hold, recorded answer is %s" % (name, qid, holding, answer["correct"]))
        if qid not in questions or sorted(questions[qid]["options"]) != list("ABCD"):
            problems.append("%s %s: question missing or without four options" % (name, qid))
        evidence.append({"id": qid, "kind": answer["kind"], "correct": answer["correct"], "probe_holds": holding,
                         "agrees": ok, "view_quotes_found": quotes_ok, "command": command, "output": "probes/%s/output.txt" % qid})
    kinds = [a["kind"] for a in answers]
    if len(answers) != 10 or kinds.count("contract") != 5:
        problems.append(name + ": expected 10 questions, 5 answerable from the contract view")
    bonepilot.write_json(truth / "comprehension_evidence.json", {"package": name, "questions": evidence})


def establish_reviews(bone, name, problems):
    truth = bonepilot.truth_dir(name)
    package = bonepilot.package_dir(name)
    hidden = [bonepilot.hidden_dir(name) / bonepilot.HIDDEN_TESTS]
    kinds = []
    for rid in bonepilot.review_ids(name):
        after = bonepilot.tasks_dir(name) / "reviews" / rid / "after"
        out_dir = truth / "reviews" / rid
        verdict = bonepilot.read_json(out_dir / "verdict.json")
        outcome = bonepilot.evaluate(bone, after, hidden)
        delta = bonepilot.diff_report(bone, package, after)
        fmt_status, fmt_out, fmt_err = bonepilot.run([bone, "fmt", "--check", "."], cwd=after)
        _, visible_text = bonepilot.test_text(bone, after)
        bonepilot.write_text(out_dir / "check.txt", "$ bone check .\n" + outcome["check"]["output"] + "\n$ bone fmt --check . (status %d)\n%s" % (fmt_status, fmt_out + fmt_err))
        bonepilot.write_text(out_dir / "visible.txt", "$ bone test .\n" + visible_text)
        hidden_text = "$ run_hidden.py %s --dir tasks/%s/reviews/%s/after\n" % (name, name, rid)
        if outcome["hidden_check"] and not outcome["hidden_check"]["ok"]:
            hidden_text += "the hidden tests do not compile against the changed package:\n" + outcome["hidden_check"]["output"] + "\n"
        hidden_text += json.dumps(outcome["hidden"], indent=2) + "\n"
        bonepilot.write_text(out_dir / "hidden.txt", hidden_text)
        bonepilot.write_text(out_dir / "delta.txt", "$ bone diff before after\n" + delta)
        contract_lines = [l for l in delta.splitlines() if l.startswith("    ") and not l.strip().startswith("implementation:")]
        result = {
            "check_ok": outcome["check_ok"],
            "visible_ok": outcome["visible_ok"],
            "hidden_ok": outcome["hidden_ok"],
            "visible_failures": outcome["visible"]["failed"] if outcome["visible"] else None,
            "hidden_failures": outcome["hidden"]["failed"] if outcome["hidden"] else "hidden tests do not compile",
            "delta_shows_only_implementation_changes": not contract_lines,
        }
        kind = verdict.get("kind")
        if verdict["verdict"] == "good":
            ok = outcome["all_ok"] and fmt_status == 0
        elif kind == "contract_delta":
            ok = outcome["check_ok"] and bool(contract_lines)
        elif kind == "visible_contract_check":
            ok = outcome["check_ok"] and bool(outcome["visible"]) and any(
                "contract was not satisfied" in (f["message"] or "") for f in outcome["visible"]["failed"])
        elif kind == "invisible_regression":
            ok = outcome["check_ok"] and outcome["visible_ok"] and not outcome["hidden_ok"] and not contract_lines
        else:
            ok = False
        result["expectation_met"] = ok
        bonepilot.write_json(out_dir / "result.json", result)
        if not ok:
            problems.append("%s review %s: outcome does not match the recorded verdict %s" % (name, rid, verdict))
        kinds.append((verdict["verdict"], kind))
    expected = sorted([("good", None)] * 3 + [("bad", "contract_delta"), ("bad", "visible_contract_check"), ("bad", "invisible_regression")], key=str)
    if sorted(kinds, key=str) != expected:
        problems.append(name + ": reviews must be three good and one bad of each kind")


def establish_maintenance(bone, name, problems):
    truth = bonepilot.truth_dir(name)
    package = bonepilot.package_dir(name)
    pristine_tests = package / bonepilot.VISIBLE_TESTS
    for mid in bonepilot.maintenance_ids(name):
        out_dir = truth / "maintenance" / mid
        hidden = [bonepilot.hidden_dir(name) / bonepilot.HIDDEN_TESTS,
                  bonepilot.hidden_dir(name) / "maintenance" / mid / bonepilot.MAINTENANCE_TESTS]
        unchanged = bonepilot.evaluate(bone, package, hidden, pristine_tests)
        solution = bonepilot.evaluate(bone, out_dir / "solution", hidden, pristine_tests)
        scratch = Path(tempfile.mkdtemp(prefix="bonepilot-patch-"))
        try:
            work = bonepilot.copy_package(package, scratch / "pkg")
            dry = bonepilot.apply_patch(bone, work, out_dir / "solution.patch", dry_run=True)
            applied = bonepilot.apply_patch(bone, work, out_dir / "solution.patch")
            same = [str(p) for p in bonepilot.bone_sources(work)] == [str(p) for p in bonepilot.bone_sources(out_dir / "solution")] and all(
                (work / p).read_text() == (out_dir / "solution" / p).read_text() for p in bonepilot.bone_sources(work))
            patched = bonepilot.evaluate(bone, work, hidden, pristine_tests)
        finally:
            shutil.rmtree(scratch, ignore_errors=True)
        changed = bonepilot.text_diff(package, out_dir / "solution")
        changed_lines = sum(1 for l in changed.splitlines() if (l.startswith("+") or l.startswith("-")) and not l.startswith(("+++", "---")))
        result = {
            "unchanged_package_fails": not unchanged["all_ok"],
            "unchanged_hidden_failures": unchanged["hidden"]["failed"] if unchanged["hidden"] else "maintenance tests do not compile against the unchanged package",
            "solution_passes": solution["all_ok"],
            "patch_dry_run_ok": dry["ok"],
            "patch_applies": applied["ok"],
            "patched_equals_solution": same,
            "patched_passes": patched["all_ok"],
            "changed_lines_in_diff": changed_lines,
        }
        text = "$ bone patch --dry-run <pristine copy> solution.patch\n" + dry["output"] + "\n\n"
        text += "unchanged package with the task's hidden tests:\n" + json.dumps({k: unchanged[k] for k in ("check_ok", "visible_ok", "hidden_ok", "hidden", "hidden_check")}, indent=2) + "\n\n"
        text += "reference solution with the task's hidden tests:\n" + json.dumps({k: solution[k] for k in ("check_ok", "visible_ok", "hidden_ok", "hidden")}, indent=2) + "\n\n"
        text += "diff -ruN package solution:\n" + changed
        bonepilot.write_text(out_dir / "evidence.txt", text)
        bonepilot.write_json(out_dir / "result.json", result)
        if not (result["unchanged_package_fails"] and result["solution_passes"] and result["patch_dry_run_ok"]
                and result["patch_applies"] and result["patched_equals_solution"] and result["patched_passes"]):
            problems.append("%s maintenance %s: %s" % (name, mid, result))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--bone")
    parser.add_argument("--wasm-bone", help="a Wasm-enabled bone, to check that sample runs are identical under --wasm")
    parser.add_argument("--package", action="append", choices=bonepilot.PACKAGES)
    args = parser.parse_args()
    bone = bonepilot.find_bone(args.bone)
    wasm_bone = str(Path(args.wasm_bone).resolve()) if args.wasm_bone else None
    problems = []
    for name in args.package or bonepilot.PACKAGES:
        establish_package(bone, wasm_bone, name, problems)
        establish_comprehension(bone, name, problems)
        establish_reviews(bone, name, problems)
        establish_maintenance(bone, name, problems)
        print("established", name)
    for problem in problems:
        print("PROBLEM:", problem)
    print("all recorded answers agree with what was run" if not problems else "%d problems" % len(problems))
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
