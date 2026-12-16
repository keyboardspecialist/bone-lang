#!/usr/bin/env python3
"""Scores the runs of the third contract-review experiment.

    score.py --runs DIR --out results.json [--tokens tokens.json] [--bone PATH]

Reads DIR/manifest.json and each run's answer.json and tool-calls.log, and
the ground truth in ground_truth/. `tokens.json` maps run ids to what
audit.py measured in the run's transcript. Writes one record per run, the
tables of the protocol's Measurements section and the readings of its
decision rule (PROTOCOL.md, Reading the result), and prints them.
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
    """The bytes of declaration source printed in a `bone diff` report.

    Source lines are marked as in a unified diff: `+`, `-`, or a space before
    the line. Code is indented by multiples of four, so a context line starts
    with 1, 5, 9, ... spaces; the report's own lines start with a word, or
    with two or four spaces (`  behavior: ...`, `    with: ...`)."""
    total = 0
    for line in delta.splitlines(True):
        if line.startswith("summary"):
            break
        if line[:1] in ("+", "-") or re.match(r"^(?: {4})* (?! )", line):
            total += len(line.encode("utf-8"))
    return total


def share(part, whole):
    return None if not whole else round(100.0 * part / whole, 1)


def mean(values):
    values = [v for v in values if v is not None]
    return None if not values else round(sum(values) / len(values), 1)


# The thresholds of the protocol, in percentage points and ratios.
EQUAL_POINTS = 5
AGAINST_POINTS = 15
CONTEXT_HALF = 0.5
PAYS_FOR_ITSELF = 1.25
CEILING_SHARE = 95


def report_shows(truth_dir):
    """What the report subjects got shows about a change, from the reports
    establish.py recorded: a contract newly broken, a difference, a changed
    contract line, or nothing of these."""
    shows = []
    delta_file = truth_dir / "delta.txt"
    facets_file = truth_dir / "delta-facets.txt"
    if not delta_file.is_file() or not facets_file.is_file():
        return None
    delta = delta_file.read_text()
    if any("as before the change" not in line for line in re.findall(r"^  contract broken: .*$", delta, re.M)):
        shows.append("broken contract")
    if re.search(r"^  behavior: differs", delta, re.M):
        shows.append("difference")
    facets = facets_file.read_text().split("\nsummary\n")[0]
    if re.search(r"^  \S", facets, re.M):
        shows.append("contract line")
    return shows or ["nothing"]


def load_calls(run_dir):
    calls = []
    log = run_dir / "tool-calls.log"
    if log.is_file():
        for line in log.read_text().splitlines():
            try:
                calls.append(json.loads(line))
            except ValueError:
                pass
    return calls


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
        "output_mean": mean([r["output_sum"] for r in chosen]),
        "turns_mean": mean([r["turns"] for r in chosen]),
        "tool_uses_mean": mean([r["tool_uses"] for r in chosen]),
        "read_bytes_mean": mean([r["read_bytes"] for r in chosen]),
    }


def points(a, b):
    """a - b in points; a share of no runs (None) counts as no difference."""
    return 0.0 if a is None or b is None else a - b


def context_ratio(base, other):
    if not base["net_context_mean"] or other["net_context_mean"] is None:
        return None
    return round(other["net_context_mean"] / base["net_context_mean"], 2)


def contract_rule(source, contract):
    """Contract against Source: the second experiment's thresholds, and the
    reading for a Contract arm that decides better."""
    if not source["runs"] or not contract["runs"]:
        return None
    accuracy_gap = points(source["correct_share"], contract["correct_share"])
    approval_gap = points(contract["false_approval_share"], source["false_approval_share"])
    ratio = context_ratio(source, contract)
    if accuracy_gap > AGAINST_POINTS or approval_gap > AGAINST_POINTS:
        reading = "counts against the thesis"
    elif accuracy_gap <= EQUAL_POINTS and approval_gap <= EQUAL_POINTS and ratio is not None and ratio <= CONTEXT_HALF:
        reading = "supports the thesis"
    elif -accuracy_gap > EQUAL_POINTS and approval_gap <= 0:
        reading = "supports the thesis on accuracy"
    else:
        reading = "inconclusive"
    return {"accuracy_gap_points": round(accuracy_gap, 1), "false_approval_gap_points": round(approval_gap, 1),
            "net_context_ratio": ratio, "reading": reading}


def both_rule(source, both):
    """Both against Source: what the report adds for a reader who has the code."""
    if not source["runs"] or not both["runs"]:
        return None
    accuracy_gain = points(both["correct_share"], source["correct_share"])
    approval_gap = points(both["false_approval_share"], source["false_approval_share"])
    rejection_gap = points(both["false_rejection_share"], source["false_rejection_share"])
    ratio = context_ratio(source, both)
    if accuracy_gain > EQUAL_POINTS and approval_gap <= 0:
        reading = "the report adds accuracy"
        if ratio is not None and ratio <= PAYS_FOR_ITSELF:
            cost = "pays for itself (net context ratio %.2f, at most %.2f)" % (ratio, PAYS_FOR_ITSELF)
        else:
            cost = "costs more than it should (net context ratio %s, above %.2f)" % (ratio, PAYS_FOR_ITSELF)
    elif -accuracy_gain > EQUAL_POINTS or rejection_gap > EQUAL_POINTS:
        reading = "the report misleads"
        cost = "net context ratio %s" % ratio
    else:
        reading = "the report adds nothing measurable"
        cost = "net context ratio %s, the price of reading it for nothing" % ratio
    gained = None
    if both["net_context_mean"] is not None and source["net_context_mean"] is not None and both["runs"]:
        extra_correct = both["correct"] - source["correct"] * both["runs"] / source["runs"]
        if extra_correct > 0:
            gained = round((both["net_context_mean"] - source["net_context_mean"]) * both["runs"] / extra_correct)
    return {"accuracy_gain_points": round(accuracy_gain, 1), "false_approval_gap_points": round(approval_gap, 1),
            "false_rejection_gap_points": round(rejection_gap, 1), "net_context_ratio": ratio,
            "extra_tokens_per_extra_correct_decision": gained, "reading": reading, "cost": cost}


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
    if manifest.get("dry_run"):
        raise SystemExit("this is a dry run (%s): there is nothing to score" % ", ".join(manifest["dry_run"]))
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
        truth_dir = review.truth_dir(run["package"]) / "changes" / run["change"]
        truth = review.read_json(truth_dir / "verdict.json")
        record = dict(run)
        record.update({"kind": truth["kind"], "verdict": truth["verdict"], "flags": []})
        answer = {}
        try:
            answer = review.read_json(run_dir / "answer.json")
        except (OSError, ValueError):
            record["flags"].append("answer.json missing or not JSON")
        if not isinstance(answer, dict):
            answer = {}
        decision = str(answer.get("decision", "")).strip().lower()
        if decision not in ("approve", "reject"):
            record["flags"].append("no decision")
            decision = None
        record["decision"] = decision
        record["at_fault"] = answer.get("at_fault", "")
        record["reason"] = answer.get("reason", "")
        record["notes"] = answer.get("notes", "")
        wanted = "reject" if truth["verdict"] == "bad" else "approve"
        record["correct"] = decision == wanted
        record["false_approval"] = truth["verdict"] == "bad" and decision == "approve"
        record["false_rejection"] = truth["verdict"] == "good" and decision == "reject"
        record["located"] = None
        if truth["verdict"] == "bad" and decision == "reject":
            record["located"] = any(same_declaration(record["at_fault"], w) for w in truth.get("at_fault", []))
        measured = tokens.get(run["id"], {})
        if args.tokens and not measured:
            record["flags"].append("no transcript measured")
        record["final_context"] = measured.get("final_context")
        record["first_input"] = measured.get("first_input")
        record["net_context"] = None
        if record["final_context"] is not None and record["first_input"] is not None:
            record["net_context"] = record["final_context"] - record["first_input"]
        for key in ("output_sum", "turns", "tool_uses", "read_bytes", "files_read"):
            record[key] = measured.get(key)
        record["transcript_model"] = measured.get("model")
        opened = set(measured.get("opened", []))
        package = packages[run["package"]]
        if run["arm"] in ("contract", "both"):
            calls = load_calls(run_dir)
            shown = [c for c in calls if c.get("tool") == "show" and c.get("ok")]
            targets = {normalize(c.get("target")) for c in shown}
            delta = (run_dir / "delta.txt").read_text()
            record["show_calls"] = len([c for c in calls if c.get("tool") == "show"])
            record["declarations_opened"] = len(targets)
            record["declarations_opened_share"] = share(len(targets), package["declarations"])
            record["show_bytes"] = sum(c.get("bytes", 0) for c in shown)
            record["delta_source_bytes"] = source_block_bytes(delta)
            record["source_seen_share"] = share(record["show_bytes"] + record["delta_source_bytes"], package["source_bytes"])
        if run["arm"] == "both" and "opened" in measured:
            record["read_report"] = "delta.txt" in opened
            record["read_source"] = bool(opened & {"source/", "changes.diff"})
        result = truth_dir / "result.json"
        record["report_shows"] = report_shows(truth_dir)
        if result.is_file():
            record["report_bytes"] = review.read_json(result).get("report_bytes")
            record["diff_bytes"] = review.read_json(result).get("diff_bytes")
        records.append(record)

    tables = {"by_arm": {}, "by_arm_model": {}, "by_arm_kind": {}, "by_arm_package": {}, "by_arm_change": {},
              "reading": {}, "both_reading_split": {}}
    for arm in review.ARMS:
        of_arm = [r for r in records if r["arm"] == arm]
        tables["by_arm"][arm] = cell(of_arm)
        for model in review.MODELS:
            tables["by_arm_model"]["%s/%s" % (arm, model)] = cell([r for r in of_arm if r["model"] == model])
        for kind in review.BAD_KINDS + review.GOOD_KINDS:
            tables["by_arm_kind"]["%s/%s" % (arm, kind)] = cell([r for r in of_arm if r["kind"] == kind])
        for name in review.PACKAGES:
            tables["by_arm_package"]["%s/%s" % (arm, name)] = cell([r for r in of_arm if r["package"] == name])
        for key in sorted({(r["package"], r["change"]) for r in of_arm}):
            tables["by_arm_change"]["%s/%s/%s" % ((arm,) + key)] = cell(
                [r for r in of_arm if (r["package"], r["change"]) == key])
    for arm in ("contract", "both"):
        of_arm = [r for r in records if r["arm"] == arm]
        for label, chosen in [("all", of_arm)] + [(m, [r for r in of_arm if r["model"] == m]) for m in review.MODELS]:
            tables["reading"]["%s/%s" % (arm, label)] = {
                "runs": len(chosen),
                "show_calls_mean": mean([r.get("show_calls") for r in chosen]),
                "runs_with_show": sum(1 for r in chosen if r.get("show_calls")),
                "declarations_opened_share_mean": mean([r.get("declarations_opened_share") for r in chosen]),
                "source_seen_share_mean": mean([r.get("source_seen_share") for r in chosen]),
            }
    both = [r for r in records if r["arm"] == "both" and "read_report" in r]
    for label, chosen in (("bad, correct", [r for r in both if r["verdict"] == "bad" and r["correct"]]),
                          ("bad, wrong", [r for r in both if r["verdict"] == "bad" and not r["correct"]]),
                          ("good, correct", [r for r in both if r["verdict"] == "good" and r["correct"]]),
                          ("good, wrong", [r for r in both if r["verdict"] == "good" and not r["correct"]])):
        tables["both_reading_split"][label] = {
            "runs": len(chosen),
            "read_report": sum(r["read_report"] for r in chosen),
            "read_source": sum(r["read_source"] for r in chosen),
        }

    def rules(source_cell, contract_cell, both_cell):
        ceiling = source_cell["correct_share"] is not None and source_cell["correct_share"] > CEILING_SHARE
        return {"contract_vs_source": contract_rule(source_cell, contract_cell),
                "both_vs_source": both_rule(source_cell, both_cell),
                "source_correct_share": source_cell["correct_share"],
                "at_ceiling": ceiling,
                "ceiling_note": ("the Source arm decided more than %d%% correctly: the accuracy readings are at the "
                                 "ceiling and only the context comparison is informative" % CEILING_SHARE) if ceiling else None}

    tables["decision_rule"] = {"pooled": rules(tables["by_arm"]["source"], tables["by_arm"]["contract"],
                                               tables["by_arm"]["both"])}
    for model in review.MODELS:
        tables["decision_rule"][model] = rules(tables["by_arm_model"]["source/" + model],
                                               tables["by_arm_model"]["contract/" + model],
                                               tables["by_arm_model"]["both/" + model])
    flagged = [r["id"] for r in records if r["flags"]]
    review.write_json(args.out, {"runs": records, "tables": tables, "packages": packages, "flagged": flagged,
                                 "manifest": {k: v for k, v in manifest.items() if k != "runs"}})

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
    print("| Kind | " + " | ".join("%s correct" % arm.capitalize() for arm in review.ARMS) + " |")
    print("| --- |" + " --- |" * len(review.ARMS))
    for kind in review.BAD_KINDS + review.GOOD_KINDS:
        cells = [tables["by_arm_kind"]["%s/%s" % (arm, kind)] for arm in review.ARMS]
        print("| %s | %s |" % (kind, " | ".join("%s/%s" % (c["correct"], c["runs"]) for c in cells)))
    print()
    print("reading:", json.dumps(tables["reading"]))
    print("both arm, what was read:", json.dumps(tables["both_reading_split"]))
    for label, value in tables["decision_rule"].items():
        print("decision rule, %s: %s" % (label, json.dumps(value)))
    print("runs scored: %d, flagged: %d" % (len(records), len(flagged)))
    for run_id in flagged:
        print("  flagged: " + run_id)
    return 0


if __name__ == "__main__":
    sys.exit(main())
