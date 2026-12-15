#!/usr/bin/env python3
"""Scores the runs of the contract-review experiment.

    score.py --runs DIR --out results.json [--tokens tokens.json] [--bone PATH]

Reads DIR/manifest.json and each run's answer.json and tool-calls.log, and
the ground truth in ground_truth/. `tokens.json` maps run ids to what
audit.py measured in the run's transcript. Writes one record per run and the
tables of the protocol's Measurements section, and prints the tables.
"""

import argparse
import json
import re
import sys
from pathlib import Path

import review


def normalize(name):
    """`function billing.tax::rate_for` and `billing.tax::rate_for` are the same."""
    name = (name or "").strip().strip("`'\"")
    name = re.sub(r"^(function|test|record|enum|type|capability|implementation)\s+", "", name)
    return name


def same_declaration(given, wanted):
    given = normalize(given)
    wanted = normalize(wanted)
    if not given:
        return False
    if given == wanted:
        return True
    # A bare name, or a name with a shorter module path, still names it.
    return wanted.endswith("::" + given.split("::")[-1]) and (
        "::" not in given or wanted.split("::")[0].endswith(given.split("::")[0]))


def source_block_bytes(delta):
    """The bytes of declaration source printed in a `bone diff` report."""
    total = 0
    inside = False
    for line in delta.splitlines(True):
        if re.match(r"^    source:\s*$", line):
            inside = True
            continue
        if inside and (line.startswith("    - ") or line.startswith("    + ") or line.startswith("      ")
                       or line.rstrip("\n") in ("    -", "    +")):
            total += len(line.encode("utf-8"))
            continue
        inside = False
    return total


def share(part, whole):
    return None if not whole else round(100.0 * part / whole, 1)


def mean(values):
    values = [v for v in values if v is not None]
    return None if not values else round(sum(values) / len(values), 1)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--runs", required=True)
    parser.add_argument("--out", required=True)
    parser.add_argument("--tokens")
    parser.add_argument("--bone")
    args = parser.parse_args()
    bone = review.find_bone(args.bone)
    runs_dir = Path(args.runs).resolve()
    manifest = review.read_json(runs_dir / "manifest.json")
    tokens = review.read_json(args.tokens) if args.tokens else {}
    packages = {}
    for name in review.PACKAGES:
        packages[name] = {
            "declarations": review.declaration_count(bone, review.package_dir(name)),
            "source_bytes": review.source_bytes(review.package_dir(name)),
        }
    records = []
    for run in manifest["runs"]:
        run_dir = runs_dir / run["dir"]
        truth = review.read_json(review.truth_dir(run["package"]) / "changes" / run["change"] / "verdict.json")
        record = dict(run)
        record.update({"kind": truth["kind"], "verdict": truth["verdict"], "flags": []})
        answer = {}
        try:
            answer = review.read_json(run_dir / "answer.json")
        except (OSError, ValueError):
            record["flags"].append("answer.json missing or not JSON")
        decision = str(answer.get("decision", "")).strip().lower() if isinstance(answer, dict) else ""
        if decision not in ("approve", "reject"):
            record["flags"].append("no decision")
            decision = None
        record["decision"] = decision
        record["at_fault"] = answer.get("at_fault", "") if isinstance(answer, dict) else ""
        record["reason"] = answer.get("reason", "") if isinstance(answer, dict) else ""
        record["notes"] = answer.get("notes", "") if isinstance(answer, dict) else ""
        wanted = "reject" if truth["verdict"] == "bad" else "approve"
        record["correct"] = decision == wanted
        record["false_approval"] = truth["verdict"] == "bad" and decision == "approve"
        record["false_rejection"] = truth["verdict"] == "good" and decision == "reject"
        record["located"] = None
        if truth["verdict"] == "bad" and decision == "reject":
            record["located"] = any(same_declaration(record["at_fault"], w) for w in truth.get("at_fault", []))
        measured = tokens.get(run["id"], {})
        record["final_context"] = measured.get("final_context")
        record["first_input"] = measured.get("first_input")
        record["net_context"] = None
        if record["final_context"] is not None and record["first_input"] is not None:
            record["net_context"] = record["final_context"] - record["first_input"]
        for key in ("output_sum", "turns", "tool_uses", "read_bytes", "files_read"):
            record[key] = measured.get(key)
        package = packages[run["package"]]
        if run["arm"] == "contract":
            calls = []
            log = run_dir / "tool-calls.log"
            if log.is_file():
                for line in log.read_text().splitlines():
                    try:
                        calls.append(json.loads(line))
                    except ValueError:
                        pass
            shown = [c for c in calls if c.get("tool") == "show" and c.get("ok")]
            targets = {normalize(c.get("target")) for c in shown}
            delta = (run_dir / "delta.txt").read_text()
            record["show_calls"] = len([c for c in calls if c.get("tool") == "show"])
            record["declarations_opened"] = len(targets)
            record["declarations_opened_share"] = share(len(targets), package["declarations"])
            record["show_bytes"] = sum(c.get("bytes", 0) for c in shown)
            record["delta_source_bytes"] = source_block_bytes(delta)
            record["source_seen_share"] = share(record["show_bytes"] + record["delta_source_bytes"], package["source_bytes"])
        records.append(record)

    def cell(chosen):
        bad = [r for r in chosen if r["verdict"] == "bad"]
        good = [r for r in chosen if r["verdict"] == "good"]
        rejected = [r for r in bad if r["decision"] == "reject"]
        return {
            "runs": len(chosen),
            "correct": sum(r["correct"] for r in chosen),
            "correct_share": share(sum(r["correct"] for r in chosen), len(chosen)),
            "bad": len(bad),
            "false_approvals": sum(r["false_approval"] for r in bad),
            "false_approval_share": share(sum(r["false_approval"] for r in bad), len(bad)),
            "good": len(good),
            "false_rejections": sum(r["false_rejection"] for r in good),
            "false_rejection_share": share(sum(r["false_rejection"] for r in good), len(good)),
            "rejections_of_bad": len(rejected),
            "located": sum(bool(r["located"]) for r in rejected),
            "no_decision": sum(r["decision"] is None for r in chosen),
            "final_context_mean": mean([r["final_context"] for r in chosen]),
            "net_context_mean": mean([r["net_context"] for r in chosen]),
            "turns_mean": mean([r["turns"] for r in chosen]),
            "tool_uses_mean": mean([r["tool_uses"] for r in chosen]),
            "read_bytes_mean": mean([r["read_bytes"] for r in chosen]),
        }

    tables = {"by_arm": {}, "by_arm_model": {}, "by_arm_kind": {}, "by_arm_package": {}, "contract_reading": {}}
    for arm in review.ARMS:
        of_arm = [r for r in records if r["arm"] == arm]
        tables["by_arm"][arm] = cell(of_arm)
        for model in review.MODELS:
            tables["by_arm_model"]["%s/%s" % (arm, model)] = cell([r for r in of_arm if r["model"] == model])
        for kind in review.BAD_KINDS + review.GOOD_KINDS:
            tables["by_arm_kind"]["%s/%s" % (arm, kind)] = cell([r for r in of_arm if r["kind"] == kind])
        for name in review.PACKAGES:
            tables["by_arm_package"]["%s/%s" % (arm, name)] = cell([r for r in of_arm if r["package"] == name])
    contract = [r for r in records if r["arm"] == "contract"]
    for label, chosen in [("all", contract)] + [(m, [r for r in contract if r["model"] == m]) for m in review.MODELS]:
        tables["contract_reading"][label] = {
            "runs": len(chosen),
            "show_calls_mean": mean([r.get("show_calls") for r in chosen]),
            "runs_with_show": sum(1 for r in chosen if r.get("show_calls")),
            "declarations_opened_share_mean": mean([r.get("declarations_opened_share") for r in chosen]),
            "source_seen_share_mean": mean([r.get("source_seen_share") for r in chosen]),
        }

    def rule(source_cell, contract_cell):
        if not source_cell["runs"] or not contract_cell["runs"]:
            return None
        accuracy_gap = source_cell["correct_share"] - contract_cell["correct_share"]
        approval_gap = contract_cell["false_approval_share"] - source_cell["false_approval_share"]
        ratio = None
        if source_cell["net_context_mean"] and contract_cell["net_context_mean"] is not None:
            ratio = round(contract_cell["net_context_mean"] / source_cell["net_context_mean"], 2)
        if accuracy_gap > 15 or approval_gap > 15:
            reading = "counts against the thesis"
        elif accuracy_gap <= 5 and approval_gap <= 5 and ratio is not None and ratio <= 0.5:
            reading = "supports the thesis"
        else:
            reading = "inconclusive"
        return {"accuracy_gap_points": round(accuracy_gap, 1), "false_approval_gap_points": round(approval_gap, 1),
                "net_context_ratio": ratio, "reading": reading}

    tables["decision_rule"] = {"pooled": rule(tables["by_arm"]["source"], tables["by_arm"]["contract"])}
    for model in review.MODELS:
        tables["decision_rule"][model] = rule(tables["by_arm_model"]["source/" + model], tables["by_arm_model"]["contract/" + model])
    flagged = [r["id"] for r in records if r["flags"]]
    review.write_json(args.out, {"runs": records, "tables": tables, "packages": packages, "flagged": flagged})

    def row(label, c):
        return "| %s | %s/%s (%s%%) | %s/%s | %s/%s | %s/%s | %s | %s |" % (
            label, c["correct"], c["runs"], c["correct_share"], c["false_approvals"], c["bad"],
            c["false_rejections"], c["good"], c["located"], c["rejections_of_bad"],
            c["final_context_mean"], c["net_context_mean"])

    print("| | Correct | Bad approved | Good rejected | Defect located | Context | Net context |")
    print("| --- | --- | --- | --- | --- | --- | --- |")
    for arm in review.ARMS:
        print(row(arm, tables["by_arm"][arm]))
        for model in review.MODELS:
            print(row("%s, %s" % (arm, model), tables["by_arm_model"]["%s/%s" % (arm, model)]))
    print()
    print("| Kind | Source correct | Contract correct |")
    print("| --- | --- | --- |")
    for kind in review.BAD_KINDS + review.GOOD_KINDS:
        s = tables["by_arm_kind"]["source/" + kind]
        c = tables["by_arm_kind"]["contract/" + kind]
        print("| %s | %s/%s | %s/%s |" % (kind, s["correct"], s["runs"], c["correct"], c["runs"]))
    print()
    print("contract arm reading:", json.dumps(tables["contract_reading"]))
    print("decision rule:", json.dumps(tables["decision_rule"]))
    print("runs scored: %d, flagged: %d" % (len(records), len(flagged)))
    for run_id in flagged:
        print("  flagged: " + run_id)
    return 0


if __name__ == "__main__":
    sys.exit(main())
