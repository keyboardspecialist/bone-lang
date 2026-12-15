#!/usr/bin/env python3
"""Scores the runs of the contract-view pilot.

    score.py --runs DIR --out RESULTS.json [--bone PATH] [--tokens TOKENS.json]

Reads DIR/manifest.json (written by prepare.py) and, for every run, its
answer.json, its deliverable and its tool-calls.log, and scores it against
ground_truth/ and hidden/:

- comprehension: each question, against the recorded answer;
- review: the decision, against the recorded verdict;
- maintenance: the Source arm's work/ or the Contract arm's change.patch
  applied to a pristine copy, then `bone check`, the visible tests (restored
  from the pristine package) and the hidden tests.

Missing, malformed or partial answers are scored as wrong and flagged.
TOKENS.json, if given, maps run ids ("arm/package/task") to token counts;
otherwise every run's `tokens` field is left null. RESULTS.json holds one
record per run and the aggregate tables of the protocol's Measurements
section; a readable summary is printed.
"""

import argparse
import json
import re
import shutil
import sys
import tempfile
from pathlib import Path

import bonepilot


def load_answer(run_dir, flags):
    path = run_dir / "answer.json"
    if not path.is_file():
        flags.append("answer.json missing")
        return None
    try:
        with open(path, encoding="utf-8") as handle:
            value = json.load(handle)
    except (ValueError, UnicodeDecodeError) as error:
        flags.append("answer.json is not valid JSON: %s" % error)
        return None
    if not isinstance(value, dict):
        flags.append("answer.json is not an object")
        return None
    notes = value.get("notes")
    if not isinstance(notes, str) or not notes.strip():
        flags.append("notes missing")
    return value


def read_log(run_dir, flags):
    calls = []
    path = run_dir / "tool-calls.log"
    if not path.is_file():
        return calls
    for number, line in enumerate(path.read_text(encoding="utf-8", errors="replace").splitlines(), 1):
        if not line.strip():
            continue
        try:
            calls.append(json.loads(line))
        except ValueError:
            flags.append("tool-calls.log line %d is not JSON" % number)
    return calls


def normalize_target(target):
    target = target.strip().strip("'\"")
    parts = target.split(None, 1)
    if len(parts) == 2 and "::" in parts[1] and "::" not in parts[0]:
        target = parts[1]
    return target


def declaration_targets(bone, package):
    view = bonepilot.contracts_view(bone, package)
    return [m.group(2) for m in re.finditer(r"^// (\S+) (.+?)  sem:1:", view, re.M)]


def size_of(paths):
    total = 0
    for path in paths:
        path = Path(path)
        if path.is_dir():
            total += sum(p.stat().st_size for p in path.rglob("*") if p.is_file())
        elif path.is_file():
            total += path.stat().st_size
    return total


def score_comprehension(record, run_dir, answer, truth, flags):
    answers = answer.get("answers") if isinstance(answer, dict) else None
    if answer is not None and not isinstance(answers, dict):
        flags.append("answers missing or not an object")
        answers = {}
    answers = answers or {}
    per_question = []
    for expected in truth["answers"]:
        given = answers.get(expected["id"])
        letter = given.strip().upper() if isinstance(given, str) else None
        if letter not in ("A", "B", "C", "D"):
            flags.append("%s unanswered or not a letter" % expected["id"])
            letter = None
        per_question.append({
            "id": expected["id"], "package": record["package"], "kind": expected["kind"], "weak_contract": expected.get("weak_contract", False),
            "given": letter, "correct": expected["correct"], "right": letter == expected["correct"],
        })
    record["questions"] = per_question
    record["correct"] = sum(q["right"] for q in per_question)
    record["total"] = len(per_question)


def score_review(record, answer, verdict, flags):
    decision = answer.get("decision") if isinstance(answer, dict) else None
    decision = decision.strip().lower() if isinstance(decision, str) else None
    if decision not in ("approve", "reject"):
        flags.append("decision missing or not approve/reject")
        decision = None
    reason = answer.get("reason") if isinstance(answer, dict) else None
    if not isinstance(reason, str) or not reason.strip():
        flags.append("reason missing")
    expected = "approve" if verdict["verdict"] == "good" else "reject"
    record.update({
        "decision": decision, "expected": expected, "right": decision == expected,
        "verdict": verdict["verdict"], "bad_kind": verdict.get("kind"),
        "touches_weak_contract": verdict.get("touches_weak_contract", False),
        "false_approval": verdict["verdict"] == "bad" and decision == "approve",
        "false_rejection": verdict["verdict"] == "good" and decision == "reject",
        "reason": reason if isinstance(reason, str) else None,
    })


def score_maintenance(bone, record, run_dir, flags):
    name = record["package"]
    mid = record["maintenance"]
    hidden = [bonepilot.hidden_dir(name) / bonepilot.HIDDEN_TESTS,
              bonepilot.hidden_dir(name) / "maintenance" / mid / bonepilot.MAINTENANCE_TESTS]
    pristine_tests = bonepilot.package_dir(name) / bonepilot.VISIBLE_TESTS
    scratch = Path(tempfile.mkdtemp(prefix="bonepilot-score-"))
    try:
        if record["arm"] == "source":
            work = run_dir / "work"
            if not work.is_dir() or not bonepilot.bone_sources(work):
                flags.append("work/ missing or empty")
                record.update({"applied": False, "success": False})
                return
            candidate = bonepilot.copy_package(work, scratch / "pkg")
            record["applied"] = True
        else:
            patch = run_dir / "change.patch"
            candidate = bonepilot.copy_package(bonepilot.package_dir(name), scratch / "pkg")
            if not patch.is_file() or not patch.read_text(encoding="utf-8", errors="replace").strip():
                flags.append("change.patch missing or empty")
                record.update({"applied": False, "success": False})
                return
            applied = bonepilot.apply_patch(bone, candidate, patch)
            record["applied"] = applied["ok"]
            record["patch_output"] = applied["output"][-2000:]
            if not applied["ok"]:
                record["success"] = False
                return
        own = bonepilot.test(bone, candidate)
        record["own_tests_pass"] = own["status"] == 0
        outcome = bonepilot.evaluate(bone, candidate, hidden, pristine_tests)
        record.update({
            "check_ok": outcome["check_ok"], "visible_ok": outcome["visible_ok"], "hidden_ok": outcome["hidden_ok"],
            "check_output": outcome["check"]["output"][-2000:] if not outcome["check_ok"] else "",
            "visible_failures": outcome["visible"]["failed"] if outcome["visible"] else None,
            "hidden_failures": outcome["hidden"]["failed"] if outcome["hidden"] else (
                outcome["hidden_check"]["output"][-2000:] if outcome["hidden_check"] else None),
            "success": outcome["all_ok"],
        })
    finally:
        shutil.rmtree(scratch, ignore_errors=True)


def fraction(numerator, denominator):
    return None if denominator == 0 else round(numerator / denominator, 4)


def aggregate(records):
    tables = {}
    arms = bonepilot.ARMS
    # Comprehension.
    comp = {}
    for arm in arms:
        rows = [r for r in records if r["arm"] == arm and r["kind"] == "comprehension"]
        questions = [q for r in rows for q in r.get("questions", [])]
        def share(select):
            chosen = [q for q in questions if select(q)]
            return {"right": sum(q["right"] for q in chosen), "total": len(chosen), "fraction": fraction(sum(q["right"] for q in chosen), len(chosen))}
        comp[arm] = {
            "overall": share(lambda q: True),
            "answerable_from_contract": share(lambda q: q["kind"] == "contract"),
            "implementation_dependent": share(lambda q: q["kind"] == "implementation"),
            "about_weak_contracts": share(lambda q: q["weak_contract"]),
            "about_other_contracts": share(lambda q: not q["weak_contract"]),
            "by_package": {p: share(lambda q, p=p: q["package"] == p) for p in bonepilot.PACKAGES},
        }
    tables["comprehension"] = comp
    # Review.
    rev = {}
    for arm in arms:
        rows = [r for r in records if r["arm"] == arm and r["kind"] == "review"]
        def share(select):
            chosen = [r for r in rows if select(r)]
            return {"right": sum(r["right"] for r in chosen), "total": len(chosen), "fraction": fraction(sum(r["right"] for r in chosen), len(chosen))}
        rev[arm] = {
            "overall": share(lambda r: True),
            "good_changes": share(lambda r: r["verdict"] == "good"),
            "bad_changes": share(lambda r: r["verdict"] == "bad"),
            "bad_contract_delta": share(lambda r: r["bad_kind"] == "contract_delta"),
            "bad_visible_contract_check": share(lambda r: r["bad_kind"] == "visible_contract_check"),
            "bad_invisible_regression": share(lambda r: r["bad_kind"] == "invisible_regression"),
            "touching_weak_contracts": share(lambda r: r["touches_weak_contract"]),
            "false_approvals": sum(r["false_approval"] for r in rows),
            "false_rejections": sum(r["false_rejection"] for r in rows),
            "no_decision": sum(r["decision"] is None for r in rows),
            "by_package": {p: share(lambda r, p=p: r["package"] == p) for p in bonepilot.PACKAGES},
        }
    tables["review"] = rev
    # Maintenance.
    main = {}
    for arm in arms:
        rows = [r for r in records if r["arm"] == arm and r["kind"] == "maintenance"]
        main[arm] = {
            "successes": sum(bool(r.get("success")) for r in rows), "attempts": len(rows),
            "by_package": {p: {"successes": sum(bool(r.get("success")) for r in rows if r["package"] == p),
                               "attempts": sum(1 for r in rows if r["package"] == p)} for p in bonepilot.PACKAGES},
        }
    tables["maintenance"] = main
    # Cost.
    cost = {}
    for arm in arms:
        cost[arm] = {}
        for kind in ("comprehension", "review", "maintenance", "all"):
            rows = [r for r in records if r["arm"] == arm and (kind == "all" or r["kind"] == kind)]
            known = [r["tokens"] for r in rows if isinstance(r.get("tokens"), (int, float))]
            cost[arm][kind] = {
                "runs": len(rows), "runs_with_tokens": len(known),
                "tokens_total": sum(known) if known else None,
                "tokens_mean": round(sum(known) / len(known), 1) if known else None,
                "given_bytes_total": sum(r["given_bytes"] for r in rows),
                "given_bytes_mean": round(sum(r["given_bytes"] for r in rows) / len(rows), 1) if rows else None,
                "shown_bytes_total": sum(r["tools"]["show_bytes"] for r in rows),
            }
    tables["cost"] = cost
    # Implementation views (Contract arm).
    rows = [r for r in records if r["arm"] == "contract"]
    views = {}
    for kind in ("comprehension", "review", "maintenance", "all"):
        chosen = [r for r in rows if kind == "all" or r["kind"] == kind]
        views[kind] = {
            "runs": len(chosen),
            "show_calls_total": sum(r["tools"]["show_calls"] for r in chosen),
            "show_calls_mean": round(sum(r["tools"]["show_calls"] for r in chosen) / len(chosen), 2) if chosen else None,
            "runs_with_a_show_call": sum(r["tools"]["show_calls"] > 0 for r in chosen),
            "fraction_of_runs_with_a_show_call": fraction(sum(r["tools"]["show_calls"] > 0 for r in chosen), len(chosen)),
            "mean_share_of_declarations_opened": round(sum(r["tools"]["declarations_opened_share"] for r in chosen) / len(chosen), 4) if chosen else None,
            "try_patch_calls_total": sum(r["tools"]["try_calls"] for r in chosen),
        }
    tables["implementation_views"] = views
    tables["source_arm_try_work_calls"] = sum(r["tools"]["try_calls"] for r in records if r["arm"] == "source")
    # The decision rule written in the protocol, computed mechanically.
    decision = {}
    c_comp = comp["contract"]["overall"]["fraction"]
    s_comp = comp["source"]["overall"]["fraction"]
    c_rev = rev["contract"]["overall"]["fraction"]
    s_rev = rev["source"]["overall"]["fraction"]
    if None not in (c_comp, s_comp, c_rev, s_rev):
        decision["comprehension_gap_points"] = round(100 * (s_comp - c_comp), 1)
        decision["review_gap_points"] = round(100 * (s_rev - c_rev), 1)
        decision["maintenance_gap_tasks"] = main["source"]["successes"] - main["contract"]["successes"]
        c_tok = cost["contract"]["all"]["tokens_total"]
        s_tok = cost["source"]["all"]["tokens_total"]
        complete = cost["contract"]["all"]["runs_with_tokens"] == cost["contract"]["all"]["runs"] and cost["source"]["all"]["runs_with_tokens"] == cost["source"]["all"]["runs"]
        decision["token_ratio_contract_to_source"] = round(c_tok / s_tok, 4) if complete and s_tok else None
        if decision["comprehension_gap_points"] > 15 or decision["review_gap_points"] > 15:
            decision["reading"] = "counts against the thesis"
        elif decision["token_ratio_contract_to_source"] is None:
            decision["reading"] = "undecided until token counts are merged"
        elif (decision["comprehension_gap_points"] <= 5 and decision["review_gap_points"] <= 5
              and decision["maintenance_gap_tasks"] <= 1 and decision["token_ratio_contract_to_source"] <= 0.6):
            decision["reading"] = "supports the thesis"
        else:
            decision["reading"] = "inconclusive"
    tables["protocol_reading"] = decision
    return tables


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--runs", required=True)
    parser.add_argument("--out", required=True)
    parser.add_argument("--bone")
    parser.add_argument("--tokens", help="JSON file mapping run ids to token counts")
    args = parser.parse_args()
    runs_dir = Path(args.runs).resolve()
    manifest = bonepilot.read_json(runs_dir / "manifest.json")
    bone = bonepilot.find_bone(args.bone or manifest.get("bone"))
    tokens = bonepilot.read_json(args.tokens) if args.tokens else {}
    truths = {name: bonepilot.read_json(bonepilot.truth_dir(name) / "comprehension.json") for name in bonepilot.PACKAGES}
    totals = {name: declaration_targets(bone, bonepilot.package_dir(name)) for name in bonepilot.PACKAGES}
    records = []
    for run in manifest["runs"]:
        run_dir = runs_dir / run["dir"]
        flags = []
        record = {k: run[k] for k in ("id", "arm", "package", "task", "kind")}
        for key in ("review", "maintenance"):
            if key in run:
                record[key] = run[key]
        record["tokens"] = tokens.get(run["id"])
        if not run_dir.is_dir():
            flags.append("run directory missing")
            answer = None
        else:
            answer = load_answer(run_dir, flags)
        if record["kind"] == "comprehension":
            score_comprehension(record, run_dir, answer, truths[run["package"]], flags)
        elif record["kind"] == "review":
            verdict = bonepilot.read_json(bonepilot.truth_dir(run["package"]) / "reviews" / run["review"] / "verdict.json")
            score_review(record, answer, verdict, flags)
        else:
            if run_dir.is_dir():
                score_maintenance(bone, record, run_dir, flags)
            else:
                record.update({"applied": False, "success": False})
        calls = read_log(run_dir, flags) if run_dir.is_dir() else []
        shows = [c for c in calls if c.get("tool") == "show"]
        opened = sorted({normalize_target(c.get("target", "")) for c in shows if c.get("ok")})
        known = set(totals[run["package"]])
        record["tools"] = {
            "show_calls": len(shows),
            "show_bytes": sum(int(c.get("bytes") or 0) for c in shows),
            "declarations_opened": opened,
            "declarations_opened_in_package": len([t for t in opened if t in known]),
            "package_declarations": len(known),
            "declarations_opened_share": round(len([t for t in opened if t in known]) / len(known), 4) if known else 0,
            "try_calls": sum(1 for c in calls if c.get("tool") in ("try-patch", "try-work")),
        }
        if record["arm"] == "source":
            given = [run_dir / "source", run_dir / "changes.diff"] if record["kind"] != "maintenance" else [run_dir / "work"]
            if record["kind"] == "maintenance":
                given_bytes = size_of([bonepilot.package_dir(run["package"])])
            else:
                given_bytes = size_of(given)
        else:
            given_bytes = size_of([run_dir / "contracts.txt", run_dir / "delta.txt"])
        record["given_bytes"] = given_bytes
        record["common_bytes"] = size_of([run_dir / "task.md"] + list(run_dir.glob("visible-tests*.txt")))
        record["flags"] = flags
        records.append(record)
    tables = aggregate(records)
    result = {"runs": records, "tables": tables,
              "flagged_runs": [r["id"] for r in records if r["flags"]],
              "token_counts_merged": sum(1 for r in records if r["tokens"] is not None)}
    bonepilot.write_json(args.out, result)
    print(json.dumps(tables, indent=2))
    print("%d runs scored, %d flagged; written to %s" % (len(records), len(result["flagged_runs"]), args.out))
    return 0


if __name__ == "__main__":
    sys.exit(main())
