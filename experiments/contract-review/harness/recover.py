#!/usr/bin/env python3
"""Recovers answers that the agent runner refused to write.

    recover.py TRANSCRIPTS RUNS agents.tsv recovered.json

For each run whose answer.json holds no decision, looks in the run's
transcript for the last attempt to write answer.json with the file-writing
tool, and, when what it tried to write is a complete answer, writes that
answer to answer.json. recovered.json lists every such run with the answer
and the error the tool gave; a run with no decision and nothing to recover
is listed as unanswered. See PROTOCOL.md, "Changes after this commit", 6.
"""

import json
import os
import sys


def decided(answer):
    return isinstance(answer, dict) and str(answer.get("decision", "")).strip().lower() in ("approve", "reject")


def main():
    transcripts, runs, table, out = sys.argv[1:5]
    rows = [line.rstrip("\n").split("\t") for line in open(table) if line.strip()]
    recovered = {}
    unanswered = []
    for agent, run in rows:
        path = os.path.join(runs, run, "answer.json")
        try:
            current = json.load(open(path))
        except (OSError, ValueError):
            current = None
        if decided(current):
            continue
        attempts = {}
        errors = {}
        for line in open(os.path.join(transcripts, agent + ".output")):
            try:
                entry = json.loads(line)
            except ValueError:
                continue
            message = entry.get("message")
            content = message.get("content") if isinstance(message, dict) else None
            if not isinstance(content, list):
                continue
            for part in content:
                if not isinstance(part, dict):
                    continue
                if part.get("type") == "tool_use" and part.get("name") == "Write":
                    arguments = part.get("input") or {}
                    if os.path.basename(arguments.get("file_path", "")) == "answer.json":
                        attempts[part.get("id")] = arguments.get("content", "")
                if part.get("type") == "tool_result" and part.get("tool_use_id") in attempts:
                    if part.get("is_error"):
                        text = part.get("content")
                        errors[part.get("tool_use_id")] = text if isinstance(text, str) else json.dumps(text)
        answer = None
        error = None
        for identity, text in attempts.items():
            try:
                candidate = json.loads(text)
            except ValueError:
                continue
            if decided(candidate):
                answer, error = candidate, errors.get(identity)
        if answer is None:
            unanswered.append(run)
            continue
        with open(path, "w") as handle:
            json.dump(answer, handle, indent=2)
            handle.write("\n")
        recovered[run] = {"agent": agent, "answer": answer, "tool_error": error}
    with open(out, "w") as handle:
        json.dump({"recovered": recovered, "unanswered": unanswered}, handle, indent=1, sort_keys=True)
    print("recovered: %d | unanswered: %d" % (len(recovered), len(unanswered)))
    for run in sorted(recovered):
        print("  recovered %s: %s" % (run, recovered[run]["answer"].get("decision")))
    for run in unanswered:
        print("  unanswered " + run)
    return 0


if __name__ == "__main__":
    sys.exit(main())
