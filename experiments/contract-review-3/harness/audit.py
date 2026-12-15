#!/usr/bin/env python3
"""Measures and audits the transcripts of the runs.

    audit.py TRANSCRIPTS RUNS tokens.json [--agents agents.tsv]

TRANSCRIPTS is a directory under which the agent runner's transcripts lie,
searched recursively. For Claude Code that is the session's directory,
`~/.claude/projects/<project>/<session>/` (its `subagents/agent-<id>.jsonl`
are the runs), or `~/.claude/projects/<project>/` for every session of the
project. RUNS is prepare.py's output directory.

Each run is matched to its transcript by the run directory named in the
agent's prompt; `--agents agents.tsv` (agent id, a tab, run id per line)
gives the match instead. A run given to more than one agent is measured on
the last one and flagged. For each run, tokens.json gets:

    agent, model        the transcript and the model that ran it
    first_input         the context of the first request (instructions and tools)
    final_context       the context of the last request plus its output
    output_sum          output tokens over the run
    turns               requests made
    tool_uses
    files_read, read_bytes   the files of the run directory opened with the
                        Read tool, and their size (text printed by shell
                        commands is not counted here)
    opened              which of the run directory's materials any tool call
                        named: delta.txt, delta-guide.md, changes.diff,
                        source/, contracts/ (`show` calls are in the run's
                        tool-calls.log, which score.py reads)

It flags a run that named a path outside its directory, started another
agent, ran a program other than `./show`, ran on a model other than its
run's, or has no transcript.
"""

import argparse
import json
import os
import re
import shlex
import sys
from pathlib import Path

import review

# Programs that only read or print; anything else a run started is flagged.
QUIET = ("cat", "ls", "grep", "rg", "head", "tail", "wc", "sed", "awk", "echo", "find", "sort", "uniq", "cut",
         "pwd", "true", "printf", "tr", "nl", "less", "diff", "test", "[", "for", "do", "done", "if", "then",
         "fi", "jq", "xargs")

# What a tool call names, by material.
MATERIALS = {
    "delta.txt": re.compile(r"delta\.txt"),
    "delta-guide.md": re.compile(r"delta-guide\.md"),
    "changes.diff": re.compile(r"changes\.diff"),
    "source/": re.compile(r"(?:^|[\s/'\"])source(?:/|\b)"),
    "contracts/": re.compile(r"(?:^|[\s/'\"])contracts(?:/|\b)"),
}

# The models of the protocol, as transcripts name them.
MODEL_WORDS = {"opus": "opus", "haiku": "haiku"}


def commands_of(command):
    """The commands of a shell line, each as its words; quoted text stays whole."""
    command = re.sub(r"<<-?\s*'?(\w+)'?.*?\n\1\b", " ", command, flags=re.S)
    command = command.replace("\n", " ; ")
    try:
        lexer = shlex.shlex(command, posix=True, punctuation_chars=True)
        lexer.whitespace_split = True
        words = list(lexer)
    except ValueError:
        words = command.split()
    commands = [[]]
    for word in words:
        if word and all(ch in "|&;()" for ch in word):
            commands.append([])
        else:
            commands[-1].append(word)
    cleaned = []
    for words in commands:
        kept = []
        skip = False
        for word in words:
            if skip:
                skip = False
                continue
            if re.match(r"^\d*[<>]+$", word):
                skip = True
                continue
            kept.append(word)
        cleaned.append(kept)
    return cleaned


def audit_one(path, run_dir):
    accepted = {run_dir, run_dir.replace("/private", "", 1)}
    output_sum = turns = tools = spawned = 0
    first = last = None
    outside = set()
    programs = set()
    read = set()
    opened = set()
    requests = {}
    for entry in review.transcript_entries(path):
        message = entry["message"]
        usage = message.get("usage")
        if usage and message.get("role") == "assistant":
            # One request is written once per block of its reply, each time
            # with the request's usage: the last one written counts.
            requests[message.get("id") or len(requests)] = usage
        content = message.get("content")
        if message.get("role") != "assistant" or not isinstance(content, list):
            continue
        for part in content:
            if not isinstance(part, dict) or part.get("type") != "tool_use":
                continue
            tools += 1
            name = part.get("name")
            arguments = part.get("input", {}) or {}
            if name in ("Agent", "Task", "SendMessage", "Workflow"):
                spawned += 1
            blob = json.dumps(arguments)
            said = " ".join(str(value) for value in arguments.values())
            for material, pattern in MATERIALS.items():
                if pattern.search(said):
                    opened.add(material)
            for found in re.findall(r'(/(?:private/tmp|tmp|Users|var|etc|usr|opt|home)[^\s"\'\\\)\;\|<>,]*)', blob):
                found = found.rstrip(".:")
                if not any(found.startswith(prefix) for prefix in accepted):
                    outside.add(found)
            if "_private" in blob or "../" in blob:
                outside.add("relative or private: " + blob[:160])
            if name == "Read":
                target = os.path.realpath(arguments.get("file_path", ""))
                if target.startswith(run_dir) and os.path.isfile(target):
                    read.add(target)
            if name == "Bash":
                for words in commands_of(arguments.get("command", "")):
                    while words and (re.match(r"^[A-Za-z_]+=", words[0]) or words[0] in ("cd", "time")):
                        words = words[2:] if words[0] == "cd" else words[1:]
                    if not words:
                        continue
                    program = words[0]
                    if program in ("./show", "show") or program.endswith("/show"):
                        continue
                    if program in QUIET:
                        continue
                    programs.add(program)
    for usage in requests.values():
        total = sum(usage.get(key, 0) or 0 for key in (
            "input_tokens", "cache_creation_input_tokens", "cache_read_input_tokens"))
        if first is None:
            first = total
        last = total + (usage.get("output_tokens", 0) or 0)
        output_sum += usage.get("output_tokens", 0) or 0
        turns += 1
    measured = {"final_context": last, "first_input": first, "output_sum": output_sum, "turns": turns,
                "tool_uses": tools, "files_read": len(read),
                "read_bytes": sum(os.path.getsize(p) for p in read), "opened": sorted(opened)}
    return measured, sorted(outside), spawned, sorted(programs)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("transcripts")
    parser.add_argument("runs")
    parser.add_argument("out")
    parser.add_argument("--agents", help="agent id<TAB>run id per line, instead of matching by prompt")
    args = parser.parse_args()
    runs_dir = Path(args.runs).resolve()
    manifest = review.read_json(runs_dir / "manifest.json")
    run_model = {run["id"]: run["model"] for run in manifest["runs"]}
    if args.agents:
        files = review.transcript_files(args.transcripts)
        located = {}
        for line in open(args.agents):
            if line.strip():
                agent, run = line.rstrip("\n").split("\t")[:2]
                if agent not in files:
                    raise SystemExit("no transcript for agent %s under %s" % (agent, args.transcripts))
                located.setdefault(run, []).append(files[agent])
    else:
        located = review.locate_transcripts(args.transcripts, runs_dir, list(run_model))
    tokens = {}
    flagged = []
    missing = []
    for run in sorted(run_model):
        paths = located.get(run, [])
        if not paths:
            missing.append(run)
            continue
        path = paths[-1]
        run_dir = os.path.realpath(str(runs_dir / run))
        measured, outside, spawned, programs = audit_one(path, run_dir)
        model = review.transcript_model(path)
        wanted = MODEL_WORDS.get(run_model[run], run_model[run])
        measured.update({"agent": str(path), "model": model, "transcripts": len(paths)})
        tokens[run] = measured
        reasons = []
        if outside:
            reasons.append("outside: %s" % outside[:6])
        if spawned:
            reasons.append("spawned agents: %d" % spawned)
        if programs:
            reasons.append("programs: %s" % programs)
        if model is None or wanted not in model:
            reasons.append("model %s, the run asks for %s" % (model, run_model[run]))
        if len(paths) > 1:
            reasons.append("%d transcripts; measured the last" % len(paths))
        if reasons:
            flagged.append((run, path.name, reasons))
    review.write_json(args.out, tokens)
    print("runs: %d | audited: %d | without transcript: %d | flagged: %d" % (
        len(run_model), len(tokens), len(missing), len(flagged)))
    for run, agent, reasons in flagged:
        print(" FLAG %s (%s) | %s" % (run, agent, " | ".join(reasons)))
    for run in missing:
        print(" NO TRANSCRIPT " + run)
    return 0


if __name__ == "__main__":
    sys.exit(main())
