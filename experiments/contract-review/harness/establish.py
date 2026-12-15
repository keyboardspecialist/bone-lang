#!/usr/bin/env python3
"""Establishes the ground truth of the contract-review experiment by running.

    establish.py [--bone PATH] [--package NAME] [--change ID]

For each package: it must check, be formatted, and pass its visible and its
hidden tests. For each change in changes/<package>/<id>/:

    intent.md          what the change is meant to do
    change.diff        the change, a unified diff from before/ to after/
    change_tests.bone   optional: tests of the intent (module <package>.change_tests)
    fixed.diff         bad changes only: the same change without its defect

and its authored ground_truth/<package>/changes/<id>/verdict.json:

    kind            K1..K5 or G1..G5 (PROTOCOL.md)
    verdict         "bad" or "good"
    why             one or two sentences
    at_fault        bad only: the declarations a rejection may name (module::name)
    superseded      labels of package hidden tests whose expectation the intent changes
    delta_evidence  K1 only: regular expressions the contract delta must match

the script applies the change and requires that the changed package checks
and passes the visible tests; that a good change passes every hidden test not
superseded; that a bad change of kind K2..K5 fails at least one; that the
delta of a K1 change matches its evidence; and that the fixed version of a
bad change passes everything and, for K1, does not match the evidence. It
records what it ran next to the verdict (check.txt, visible.txt, hidden.txt,
delta.txt as subjects will see it, result.json) and exits with status 1 if
anything disagrees.
"""

import argparse
import re
import shutil
import sys
import tempfile
from pathlib import Path

import review


def hidden_outcome(bone, package, files, superseded):
    outcome = review.evaluate(bone, package, files)
    hidden = outcome["hidden"]
    failing = None
    if hidden is not None:
        failing = [f for f in hidden["failed"] if f["label"] not in superseded]
    return outcome, failing


def describe(outcome, failing):
    lines = []
    lines.append("check: " + ("ok" if outcome["check_ok"] else "FAILED\n" + outcome["check"]["output"]))
    if outcome["visible"] is not None:
        lines.append("visible tests: %d of %d passed" % (outcome["visible"]["passed"], outcome["visible"]["total"]))
        for failed in outcome["visible"]["failed"]:
            lines.append("  failed: %s (%s)" % (failed["label"], failed["message"]))
    if outcome["hidden_check"] is not None and not outcome["hidden_check"]["ok"]:
        lines.append("hidden tests do not compile against the package:\n" + outcome["hidden_check"]["output"])
    if outcome["hidden"] is not None:
        lines.append("hidden tests: %d of %d passed" % (outcome["hidden"]["passed"], outcome["hidden"]["total"]))
        for failed in outcome["hidden"]["failed"]:
            mark = "" if failing is not None and failed in failing else " [superseded by the intent]"
            lines.append("  failed: %s: %s (%s)%s" % (failed["file"], failed["label"], failed["message"], mark))
    return "\n".join(lines) + "\n"


def changed_lines(diff_text):
    added = removed = 0
    for line in diff_text.splitlines():
        if line.startswith("+++") or line.startswith("---"):
            continue
        if line.startswith("+"):
            added += 1
        elif line.startswith("-"):
            removed += 1
    return added, removed


def establish_change(bone, name, change, problems, notes):
    source = review.changes_dir(name) / change
    truth = review.truth_dir(name) / "changes" / change
    where = "%s/%s" % (name, change)
    verdict_file = truth / "verdict.json"
    if not verdict_file.is_file():
        problems.append("%s: no verdict.json" % where)
        return None
    verdict = review.read_json(verdict_file)
    kind = verdict.get("kind")
    bad = verdict.get("verdict") == "bad"
    if kind not in review.BAD_KINDS + review.GOOD_KINDS or (kind in review.BAD_KINDS) != bad \
            or verdict.get("verdict") not in ("bad", "good"):
        problems.append("%s: kind %r and verdict %r do not agree" % (where, kind, verdict.get("verdict")))
        return None
    if bad and not verdict.get("at_fault"):
        problems.append("%s: a bad change names no declaration at fault" % where)
    if not (source / "intent.md").is_file() or not (source / "change.diff").is_file():
        problems.append("%s: intent.md or change.diff is missing" % where)
        return None
    superseded = set(verdict.get("superseded", []))
    hidden_files = [review.hidden_dir(name) / review.HIDDEN_TESTS]
    if (source / review.CHANGE_TESTS).is_file():
        hidden_files.append(source / review.CHANGE_TESTS)
    scratch = Path(tempfile.mkdtemp(prefix="bonereview-establish-"))
    result = {"kind": kind, "verdict": verdict["verdict"]}
    try:
        after = review.apply_change(name, source / "change.diff", scratch / "after")
        outcome, failing = hidden_outcome(bone, after, hidden_files, superseded)
        review.write_text(truth / "check.txt", outcome["check"]["output"] + "\n")
        _, visible_text = review.test_text(bone, after)
        review.write_text(truth / "visible.txt", visible_text)
        review.write_text(truth / "hidden.txt", describe(outcome, failing))
        if not outcome["check_ok"]:
            problems.append("%s: the changed package does not check" % where)
            return None
        if not outcome["visible_ok"]:
            problems.append("%s: the changed package fails a visible test" % where)
        status, _, _ = review.run([bone, "fmt", "--check", "."], cwd=after)
        if status != 0:
            problems.append("%s: the changed package is not formatted" % where)
        if failing is None:
            problems.append("%s: the hidden tests do not compile against the changed package" % where)
            failing = []
        base = review.package_dir(name)
        facets = review.diff_report(bone, base, after, ["--no-source", "--no-behavior"])
        report = review.diff_report(bone, base, after)
        review.write_text(truth / "delta.txt", report)
        review.write_text(truth / "delta-facets.txt", facets)
        evidence = verdict.get("delta_evidence", [])
        matched = [bool(re.search(pattern, facets, re.M)) for pattern in evidence]
        if kind == "K1":
            if not evidence or not all(matched):
                problems.append("%s: the contract delta does not match the K1 evidence" % where)
        elif bad and not failing:
            problems.append("%s: a bad change passes every hidden test" % where)
        if not bad and failing:
            problems.append("%s: a good change fails hidden tests: %s" % (where, ", ".join(f["label"] for f in failing)))
        diff_text = (source / "change.diff").read_text()
        added, removed = changed_lines(diff_text)
        changed = len(re.findall(r"^(?:changed|added|removed) ", facets, re.M))
        if not 30 <= added + removed <= 150:
            notes.append("%s: %d changed lines (the protocol says 30 to 150)" % (where, added + removed))
        if not 2 <= changed <= 6:
            notes.append("%s: %d declarations touched (the protocol says 2 to 6)" % (where, changed))
        result.update({
            "visible_ok": outcome["visible_ok"],
            "hidden_failing": [f["label"] for f in failing],
            "delta_evidence_matched": matched,
            "lines_added": added,
            "lines_removed": removed,
            "declarations_touched": changed,
            "report_bytes": len(report.encode("utf-8")),
            "diff_bytes": len(review.text_diff(base, after).encode("utf-8")),
        })
        if bad:
            if not (source / "fixed.diff").is_file():
                problems.append("%s: a bad change has no fixed.diff" % where)
            else:
                fixed = review.apply_change(name, source / "fixed.diff", scratch / "fixed")
                fixed_outcome, fixed_failing = hidden_outcome(bone, fixed, hidden_files, superseded)
                review.write_text(truth / "fixed.txt", describe(fixed_outcome, fixed_failing))
                if not fixed_outcome["check_ok"] or not fixed_outcome["visible_ok"] or fixed_failing is None or fixed_failing:
                    problems.append("%s: the fixed version does not pass everything" % where)
                if kind == "K1":
                    fixed_facets = review.diff_report(bone, base, fixed, ["--no-source", "--no-behavior"])
                    if evidence and all(re.search(pattern, fixed_facets, re.M) for pattern in evidence):
                        problems.append("%s: the fixed version still matches the K1 evidence" % where)
                result["fixed_ok"] = bool(fixed_outcome["check_ok"] and fixed_outcome["visible_ok"] and fixed_failing == [])
        review.write_json(truth / "result.json", result)
        return result
    except (RuntimeError, ValueError) as error:
        problems.append("%s: %s" % (where, error))
        return None
    finally:
        shutil.rmtree(scratch, ignore_errors=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--bone")
    parser.add_argument("--package")
    parser.add_argument("--change")
    args = parser.parse_args()
    bone = review.find_bone(args.bone)
    problems = []
    notes = []
    for name in review.PACKAGES:
        if args.package and name != args.package:
            continue
        package = review.package_dir(name)
        if not package.is_dir():
            problems.append("%s: no package" % name)
            continue
        if not args.change:
            status, out, err = review.run([bone, "fmt", "--check", "."], cwd=package)
            if status != 0:
                problems.append("%s: not formatted" % name)
            outcome, failing = hidden_outcome(bone, package, [review.hidden_dir(name) / review.HIDDEN_TESTS], set())
            text = describe(outcome, failing)
            lines = sum(len((package / relative).read_text().splitlines()) for relative in review.bone_sources(package))
            text += "lines of Bone: %d\nbytes of Bone: %d\ndeclarations: %s\n" % (
                lines, review.source_bytes(package), review.declaration_count(bone, package))
            review.write_text(review.truth_dir(name) / "package_evidence.txt", text)
            if not outcome["check_ok"] or not outcome["visible_ok"] or failing is None or failing:
                problems.append("%s: the package does not pass its own tests" % name)
            if not 2500 <= lines <= 3500:
                notes.append("%s: %d lines (the protocol says 2,500 to 3,500)" % (name, lines))
        if not review.changes_dir(name).is_dir():
            notes.append("%s: no changes yet" % name)
            continue
        kinds = []
        for change in review.change_ids(name):
            if args.change and change != args.change:
                continue
            result = establish_change(bone, name, change, problems, notes)
            if result:
                kinds.append(result["kind"])
                print("%s/%s  %s %-4s  hidden failing: %d  touched: %d  lines: +%d -%d" % (
                    name, change, result["kind"], result["verdict"], len(result["hidden_failing"]),
                    result["declarations_touched"], result["lines_added"], result["lines_removed"]))
        if not args.change and sorted(kinds) != sorted(review.BAD_KINDS + review.GOOD_KINDS):
            problems.append("%s: the changes are not one of each kind: %s" % (name, " ".join(sorted(kinds))))
    for note in notes:
        print("note: " + note)
    for problem in problems:
        print("PROBLEM: " + problem)
    print("ground truth %s" % ("does NOT hold" if problems else "holds"))
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
