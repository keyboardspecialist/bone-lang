#!/usr/bin/env python3
"""Recovers answers that the agent runner refused to write.

    recover.py TRANSCRIPTS RUNS recovered.json [--agents agents.tsv]

TRANSCRIPTS and `--agents` are as for audit.py. For each run whose
answer.json holds no decision, looks in the run's transcript (the last, if
there are several) for the last attempt to write answer.json with the
file-writing tool, and, when what it tried to write is a complete answer,
writes that answer to answer.json. recovered.json lists every such run with
the answer and the error the tool gave; a run with no decision and nothing to
recover is listed as unanswered. See PROTOCOL.md, Integrity.
"""

import argparse
import json
import os
import sys
from pathlib import Path

import review


def decided(answer):
    return isinstance(answer, dict) and str(answer.get("decision", "")).strip().lower() in ("approve", "reject")


def attempted_answer(path):
    """The last complete answer the transcript tried to write, and the tool's error."""
    attempts = []
    errors = {}
    for entry in review.transcript_entries(path):
        content = entry["message"].get("content")
        if not isinstance(content, list):
            continue
        for part in content:
            if not isinstance(part, dict):
                continue
            if part.get("type") == "tool_use" and part.get("name") == "Write":
                arguments = part.get("input") or {}
                if os.path.basename(arguments.get("file_path", "")) == "answer.json":
                    attempts.append((part.get("id"), arguments.get("content", "")))
            if part.get("type") == "tool_result" and part.get("is_error"):
                text = part.get("content")
                errors[part.get("tool_use_id")] = text if isinstance(text, str) else json.dumps(text)
    answer = error = None
    for identity, text in attempts:
        try:
            candidate = json.loads(text)
        except ValueError:
            continue
        if decided(candidate):
            answer, error = candidate, errors.get(identity)
    return answer, error


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("transcripts")
    parser.add_argument("runs")
    parser.add_argument("out")
    parser.add_argument("--agents")
    args = parser.parse_args()
    runs_dir = Path(args.runs).resolve()
    manifest = review.read_json(runs_dir / "manifest.json")
    run_ids = [run["id"] for run in manifest["runs"]]
    if args.agents:
        files = review.transcript_files(args.transcripts)
        located = {}
        for line in open(args.agents):
            if line.strip():
                agent, run = line.rstrip("\n").split("\t")[:2]
                if agent in files:
                    located.setdefault(run, []).append(files[agent])
    else:
        located = review.locate_transcripts(args.transcripts, runs_dir, run_ids)
    recovered = {}
    unanswered = []
    for run in run_ids:
        path = runs_dir / run / "answer.json"
        try:
            current = review.read_json(path)
        except (OSError, ValueError):
            current = None
        if decided(current):
            continue
        transcripts = located.get(run, [])
        answer, error = attempted_answer(transcripts[-1]) if transcripts else (None, None)
        if answer is None:
            unanswered.append(run)
            continue
        review.write_json(path, answer)
        recovered[run] = {"agent": str(transcripts[-1]), "answer": answer, "tool_error": error}
    review.write_json(args.out, {"recovered": recovered, "unanswered": unanswered})
    print("recovered: %d | unanswered: %d" % (len(recovered), len(unanswered)))
    for run in sorted(recovered):
        print("  recovered %s: %s" % (run, recovered[run]["answer"].get("decision")))
    for run in unanswered:
        print("  unanswered " + run)
    return 0


if __name__ == "__main__":
    sys.exit(main())
