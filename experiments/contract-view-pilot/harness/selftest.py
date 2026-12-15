#!/usr/bin/env python3
"""Proves that the harness works before any subject sees it.

    selftest.py [--bone PATH] [--keep DIR]

1. Compiles and tests every snippet of cheatsheet.md.
2. Prepares all 54 run directories and checks their contents: the files each
   arm must have, no package source in any Contract-arm directory, nothing
   from ground_truth/ or hidden/ in any run directory or tool, and the same
   instruction wording for both arms where the arms do not differ.
3. Fills every answer from the ground truth, applies the reference
   maintenance solutions through both arms' paths (work/ and change.patch),
   exercises the show / try-patch / try-work tools, and expects perfect
   scores and exact tool counts.
4. Fills deliberately wrong answers and no-op maintenance changes and
   expects zero.
5. Writes missing, malformed and partial answers and expects them to be
   flagged and scored as wrong without crashing, and merges token counts.

Exit status 0 when every check passes.
"""

import argparse
import json
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

import bonepilot

HARNESS = Path(__file__).resolve().parent
FAILURES = []


def expect(condition, message):
    if not condition:
        FAILURES.append(message)
        print("FAIL:", message)
    return condition


def python(script, *args):
    done = subprocess.run([sys.executable, str(HARNESS / script)] + [str(a) for a in args], capture_output=True, text=True)
    return done.returncode, done.stdout, done.stderr


def check_cheatsheet(bone):
    text = (bonepilot.MATERIALS / "cheatsheet.md").read_text()
    blocks = re.findall(r"```bone\n(.*?)```", text, re.S)
    expect(len(blocks) >= 3, "cheatsheet has at least three Bone snippets")
    expect(len(text.splitlines()) <= 130, "cheatsheet is about a page (%d lines)" % len(text.splitlines()))
    for name in bonepilot.PACKAGES:
        for module in {m for m in re.findall(r"^module (\S+)", "".join((bonepilot.package_dir(name) / p).read_text() for p in bonepilot.bone_sources(bonepilot.package_dir(name))), re.M)}:
            expect(module not in text, "cheatsheet does not mention package module " + module)
    scratch = Path(tempfile.mkdtemp(prefix="selftest-cheatsheet-"))
    try:
        for index, block in enumerate(blocks):
            directory = scratch / ("snippet%d" % index)
            directory.mkdir()
            (directory / "main.bone").write_text(block)
            checked = bonepilot.check(bone, directory)
            expect(checked["ok"], "cheatsheet snippet %d checks: %s" % (index, checked["output"]))
            tested = bonepilot.test(bone, directory)
            expect(all(r["status"] == "passed" for r in tested["results"]), "cheatsheet snippet %d tests pass" % index)
    finally:
        shutil.rmtree(scratch, ignore_errors=True)


def body_lines(bone, name):
    """Distinctive source lines that appear in a function body but not in the contract view."""
    package = bonepilot.package_dir(name)
    view = set(l.strip() for l in bonepilot.contracts_view(bone, package).splitlines())
    found = set()
    for path in bonepilot.bone_sources(package):
        for line in (package / path).read_text().splitlines():
            stripped = line.strip()
            if len(stripped) >= 24 and stripped not in view and not stripped.startswith(("use ", "///", "//")):
                found.add(stripped)
    return found


def hidden_markers():
    markers = {"hidden_tests", "maintenance_tests", "ground_truth", "verdict.json", "probe_q"}
    for path in (bonepilot.MATERIALS / "hidden").rglob("*.bone"):
        markers.update(re.findall(r'^test "([^"]+)"', path.read_text(), re.M))
    return markers


def check_layout(bone, out, manifest):
    runs = manifest["runs"]
    expect(len(runs) == 54, "54 runs prepared (%d)" % len(runs))
    expect(len({r["id"] for r in runs}) == 54, "run ids are unique")
    for arm in bonepilot.ARMS:
        for name in bonepilot.PACKAGES:
            expect(len([r for r in runs if r["arm"] == arm and r["package"] == name]) == 9, "9 runs for %s/%s" % (arm, name))
    markers = hidden_markers()
    bodies = {name: body_lines(bone, name) for name in bonepilot.PACKAGES}
    materials = str(bonepilot.MATERIALS)
    for run in runs:
        run_dir = out / run["dir"]
        expect(run_dir.is_dir(), run["id"] + " exists")
        for required in ("INSTRUCTIONS.md", "cheatsheet.md", "task.md", "answer.json"):
            expect((run_dir / required).is_file(), "%s has %s" % (run["id"], required))
        files = [p for p in run_dir.rglob("*") if p.is_file()]
        texts = {p: p.read_text(encoding="utf-8", errors="replace") for p in files}
        for path, text in texts.items():
            for marker in markers:
                expect(marker not in text, "%s: %s contains hidden or ground-truth text %r" % (run["id"], path.name, marker))
            expect(materials + "/ground_truth" not in text and materials + "/hidden" not in text and materials + "/tasks" not in text,
                   "%s: %s refers to the materials directory" % (run["id"], path.name))
        answer = bonepilot.read_json(run_dir / "answer.json")
        expect(all(v in ("", {}) or (isinstance(v, dict) and all(x == "" for x in v.values())) for v in answer.values()),
               run["id"] + ": answer.json template is empty")
        instructions = texts[run_dir / "INSTRUCTIONS.md"]
        for word in ("hypothesis", "thesis", "contract arm", "source arm", "experiment", "Contract arm", "Source arm"):
            expect(word not in instructions, "%s: instructions mention %r" % (run["id"], word))
        expect(str(run_dir) in instructions, run["id"] + ": instructions name the run directory")
        if run["arm"] == "contract":
            expect(not any(p.suffix == ".bone" for p in files), run["id"] + ": no .bone file in a Contract-arm directory")
            expect(not (run_dir / "source").exists() and not (run_dir / "work").exists(), run["id"] + ": no source/ or work/")
            present = {l.strip() for text in texts.values() for l in text.splitlines()}
            leaked = [line for line in bodies[run["package"]] if line in present]
            expect(not leaked, "%s: package body text in the run directory: %r" % (run["id"], leaked[:3]))
            expect((run_dir / "contracts.txt").is_file() and (run_dir / "show").is_file(), run["id"] + ": contracts.txt and show")
            if run["kind"] == "review":
                expect((run_dir / "delta.txt").is_file(), run["id"] + ": delta.txt")
            if run["kind"] == "maintenance":
                expect((run_dir / "try-patch").is_file() and (run_dir / "change.patch").is_file(), run["id"] + ": try-patch and change.patch")
        else:
            if run["kind"] == "maintenance":
                expect(bonepilot.bone_sources(run_dir / "work") == bonepilot.bone_sources(bonepilot.package_dir(run["package"])), run["id"] + ": work/ has the package")
            else:
                expect(bonepilot.bone_sources(run_dir / "source") == bonepilot.bone_sources(bonepilot.package_dir(run["package"])), run["id"] + ": source/ has the package")
                for path in bonepilot.bone_sources(run_dir / "source"):
                    expect((run_dir / "source" / path).read_text() == (bonepilot.package_dir(run["package"]) / path).read_text(), run["id"] + ": source/ is the pristine package")
            if run["kind"] == "review":
                expect((run_dir / "changes.diff").is_file(), run["id"] + ": changes.diff")
        # The same task gets the same task statement, cheat sheet and test results in both arms.
        if run["arm"] == "source":
            other = out / run["dir"].replace("source/", "contract/", 1)
            for common in ["task.md", "cheatsheet.md"] + [p.name for p in run_dir.glob("visible-tests*.txt")]:
                expect((other / common).read_text() == (run_dir / common).read_text(), "%s: %s is the same in both arms" % (run["id"], common))
            mine = (run_dir / "INSTRUCTIONS.md").read_text()
            theirs = (other / "INSTRUCTIONS.md").read_text()
            for heading in ("## Rules", "## Your answer"):
                expect(section(mine, heading).replace("source/", "contract/") == section(theirs, heading), "%s: %r section is the same in both arms" % (run["id"], heading))
    # The private store holds package sources only.
    for path in (out / "_private").rglob("*"):
        if path.is_file():
            expect(path.suffix == ".bone" and path.name not in (bonepilot.HIDDEN_TESTS, bonepilot.MAINTENANCE_TESTS) and not path.name.startswith("probe_"),
                   "_private holds only package sources: " + str(path))


def section(text, heading):
    start = text.find(heading)
    if start < 0:
        return None
    end = text.find("\n## ", start + 1)
    return text[start:end if end >= 0 else len(text)]


def run_tool(run_dir, argv):
    return subprocess.run(argv, cwd=run_dir, capture_output=True, text=True)


def fill(out, manifest, mode):
    """mode is 'perfect' or 'wrong'. Returns the expected tool counts."""
    shows = {}
    tries = {}
    for run in manifest["runs"]:
        run_dir = out / run["dir"]
        name = run["package"]
        truth = bonepilot.truth_dir(name)
        if run["kind"] == "comprehension":
            answers = bonepilot.read_json(truth / "comprehension.json")["answers"]
            letters = {}
            for a in answers:
                letters[a["id"]] = a["correct"] if mode == "perfect" else "ABCD"[("ABCD".index(a["correct"]) + 1) % 4]
            bonepilot.write_json(run_dir / "answer.json", {"answers": letters, "notes": "selftest"})
        elif run["kind"] == "review":
            verdict = bonepilot.read_json(truth / "reviews" / run["review"] / "verdict.json")["verdict"]
            right = "approve" if verdict == "good" else "reject"
            wrong = "reject" if verdict == "good" else "approve"
            bonepilot.write_json(run_dir / "answer.json", {"decision": right if mode == "perfect" else wrong, "reason": "selftest", "notes": "selftest"})
        else:
            bonepilot.write_json(run_dir / "answer.json", {"notes": "selftest"})
            solution = truth / "maintenance" / run["maintenance"]
            if run["arm"] == "source":
                if mode == "perfect":
                    shutil.rmtree(run_dir / "work")
                    bonepilot.copy_package(solution / "solution", run_dir / "work")
                done = run_tool(run_dir, ["./try-work"])
                expect((done.returncode == 0) == (mode == "perfect") or mode == "wrong",
                       "%s: try-work on the reference solution passes: %s" % (run["id"], done.stdout[-500:]))
                tries[run["id"]] = 1
            else:
                if mode == "perfect":
                    shutil.copyfile(solution / "solution.patch", run_dir / "change.patch")
                else:
                    # A no-op: replace one declaration with its own text.
                    target = re.search(r"^// function (\S+)  sem:1:\S+  base fp:([0-9a-f]+)$", (run_dir / "contracts.txt").read_text(), re.M)
                    shown = run_tool(run_dir, ["./show", target.group(1)]).stdout
                    body = "\n".join(shown.splitlines()[1:])
                    bonepilot.write_text(run_dir / "change.patch", "bone-patch 1\n\nreplace %s\nbase fp:%s\n<<<\n%s\n>>>\n" % (target.group(1), target.group(2), body))
                    shows[run["id"]] = shows.get(run["id"], 0) + 1
                done = run_tool(run_dir, ["./try-patch"])
                expect(done.returncode == 0, "%s: try-patch applies and the visible tests pass (%s)" % (run["id"], mode))
                tries[run["id"]] = 1
        if run["arm"] == "contract" and run["kind"] != "maintenance":
            # Open two declarations, one of them twice; a bad target is counted as a call but not as opened.
            targets = re.findall(r"^// function (\S+)  sem:1:", (run_dir / "contracts.txt").read_text(), re.M)
            prefix = ["--after"] if run["kind"] == "review" else []
            for target in [targets[0], targets[1], targets[0], "no.such::thing"]:
                run_tool(run_dir, ["./show"] + prefix + [target])
            shows[run["id"]] = shows.get(run["id"], 0) + 4
    return shows, tries


def score(out, results, tokens=None):
    args = ["score.py", "--runs", out, "--out", results]
    if tokens:
        args += ["--tokens", tokens]
    status, stdout, stderr = python(*args)
    expect(status == 0, "score.py runs: " + stderr[-2000:])
    return bonepilot.read_json(results)


def check_counts(result, shows, tries, mode):
    tables = result["tables"]
    perfect = mode == "perfect"
    for arm in bonepilot.ARMS:
        comp = tables["comprehension"][arm]
        expect(comp["overall"]["total"] == 30 and comp["overall"]["right"] == (30 if perfect else 0), "%s %s: comprehension %s" % (mode, arm, comp["overall"]))
        expect(comp["answerable_from_contract"]["total"] == 15 and comp["implementation_dependent"]["total"] == 15, "%s %s: 15 + 15 questions" % (mode, arm))
        rev = tables["review"][arm]
        expect(rev["overall"]["total"] == 18 and rev["overall"]["right"] == (18 if perfect else 0), "%s %s: review %s" % (mode, arm, rev["overall"]))
        for kind in ("bad_contract_delta", "bad_visible_contract_check", "bad_invisible_regression"):
            expect(rev[kind]["total"] == 3, "%s %s: three reviews of kind %s" % (mode, arm, kind))
        expect(rev["false_approvals"] == (0 if perfect else 9) and rev["false_rejections"] == (0 if perfect else 9), "%s %s: false approvals and rejections" % (mode, arm))
        main = tables["maintenance"][arm]
        expect(main["attempts"] == 6 and main["successes"] == (6 if perfect else 0), "%s %s: maintenance %s" % (mode, arm, main))
    for record in result["runs"]:
        expect(not record["flags"], "%s: %s is not flagged: %s" % (mode, record["id"], record["flags"]))
        expect(record["tools"]["show_calls"] == shows.get(record["id"], 0), "%s: %s show calls %d, expected %d" % (mode, record["id"], record["tools"]["show_calls"], shows.get(record["id"], 0)))
        expect(record["tools"]["try_calls"] == tries.get(record["id"], 0), "%s: %s try calls" % (mode, record["id"]))
        if record["arm"] == "contract" and record["kind"] != "maintenance":
            expect(record["tools"]["declarations_opened_in_package"] == 2, "%s: %s opened two declarations" % (mode, record["id"]))
        expect(record["given_bytes"] > 0, "%s: %s given bytes recorded" % (mode, record["id"]))
        expect(record["tokens"] is None, "%s: %s tokens left empty" % (mode, record["id"]))
    views = tables["implementation_views"]["all"]
    expect(views["runs"] == 27 and views["show_calls_total"] == sum(v for k, v in shows.items() if k.startswith("contract/")), "%s: show call total" % mode)
    expect(tables["implementation_views"]["comprehension"]["runs_with_a_show_call"] == 3, "%s: runs with a show call" % mode)


def check_malformed(out, manifest, results_path):
    runs = {r["id"]: r for r in manifest["runs"]}
    cases = {
        "source/stock_allocation/comprehension": None,
        "contract/stock_allocation/comprehension": "{not json",
        "source/room_booking/comprehension": json.dumps({"answers": {"q1": "d", "q2": "A", "q3": 7}}),
        "contract/room_booking/review-r1": json.dumps({"decision": "maybe"}),
        "source/timesheet/review-r2": json.dumps(["reject"]),
        "contract/timesheet/maintenance-m1": json.dumps({"notes": "x"}),
    }
    for run_id, content in cases.items():
        path = out / runs[run_id]["dir"] / "answer.json"
        if content is None:
            path.unlink()
        else:
            path.write_text(content)
    (out / runs["contract/timesheet/maintenance-m1"]["dir"] / "change.patch").write_text("this is not a patch\n")
    (out / runs["contract/timesheet/maintenance-m1"]["dir"] / "tool-calls.log").write_text("garbage\n")
    shutil.rmtree(out / runs["source/timesheet/maintenance-m2"]["dir"] / "work")
    tokens = {r["id"]: 1000 if r["arm"] == "contract" else 2000 for r in manifest["runs"]}
    tokens_path = out.parent / "tokens.json"
    bonepilot.write_json(tokens_path, tokens)
    result = score(out, results_path, tokens_path)
    by_id = {r["id"]: r for r in result["runs"]}
    for run_id in cases:
        expect(by_id[run_id]["flags"], "malformed %s is flagged" % run_id)
    expect(by_id["source/stock_allocation/comprehension"]["correct"] == 0, "missing answer scores 0")
    expect(by_id["contract/stock_allocation/comprehension"]["correct"] == 0, "invalid JSON scores 0")
    rb = bonepilot.read_json(bonepilot.truth_dir("room_booking") / "comprehension.json")["answers"]
    partial = sum(1 for a in rb if a["id"] in ("q1", "q2") and a["correct"] == {"q1": "D", "q2": "A"}[a["id"]])
    expect(by_id["source/room_booking/comprehension"]["correct"] == partial, "partial answers score only what is right")
    expect(not by_id["contract/room_booking/review-r1"]["right"] and not by_id["source/timesheet/review-r2"]["right"], "bad decisions score wrong")
    expect(not by_id["contract/timesheet/maintenance-m1"]["success"] and not by_id["contract/timesheet/maintenance-m1"]["applied"], "a malformed patch fails")
    expect(not by_id["source/timesheet/maintenance-m2"]["success"], "a missing work/ fails")
    cost = result["tables"]["cost"]
    expect(cost["contract"]["all"]["tokens_total"] == 27000 and cost["source"]["all"]["tokens_total"] == 54000, "token totals merged")
    expect(result["tables"]["protocol_reading"].get("token_ratio_contract_to_source") == 0.5, "token ratio computed")
    expect(result["token_counts_merged"] == 54, "54 token counts merged")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--bone")
    parser.add_argument("--keep", help="keep the prepared run directories here")
    args = parser.parse_args()
    bone = bonepilot.find_bone(args.bone)
    check_cheatsheet(bone)
    base = Path(args.keep).resolve() if args.keep else Path(tempfile.mkdtemp(prefix="selftest-"))
    try:
        for mode in ("perfect", "wrong", "malformed"):
            out = base / ("runs-" + mode)
            status, stdout, stderr = python("prepare.py", "--bone", bone, "--out", out)
            if not expect(status == 0, "prepare.py runs: " + stderr[-2000:]):
                break
            manifest = bonepilot.read_json(out / "manifest.json")
            if mode == "perfect":
                check_layout(bone, out, manifest)
            if mode == "malformed":
                fill(out, manifest, "perfect")
                check_malformed(out, manifest, base / "results-malformed.json")
                print("checked malformed answers and token merging")
                continue
            shows, tries = fill(out, manifest, mode)
            result = score(out, base / ("results-%s.json" % mode))
            check_counts(result, shows, tries, mode)
            print("checked", mode)
    finally:
        if not args.keep:
            shutil.rmtree(base, ignore_errors=True)
    if FAILURES:
        print("selftest FAILED: %d problems" % len(FAILURES))
        return 1
    print("selftest passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
