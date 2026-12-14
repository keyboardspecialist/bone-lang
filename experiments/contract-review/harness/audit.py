#!/usr/bin/env python3
"""Measures and audits the transcripts of the runs.

    audit.py TRANSCRIPTS RUNS agents.tsv tokens.json

TRANSCRIPTS is the directory of the agent runner's per-agent transcripts
(<agent>.output, JSON lines); agents.tsv has one line per run, the agent's id
and the run id separated by a tab. For each run it writes to tokens.json:

    first_input    the context of the first request (instructions and tools)
    final_context  the context of the last request plus its output
    output_sum     output tokens over the run
    turns          requests made
    tool_uses
    files_read, read_bytes   the files of the run directory opened with the
                   Read tool, and their size (text printed by shell commands
                   is not counted here)

and it flags a run that named a path outside its directory, started another
agent, or ran a program other than `./show`.
"""

import json
import os
import re
import shlex
import sys

# Programs that only read or print; anything else a run started is flagged.
QUIET = ("cat", "ls", "grep", "rg", "head", "tail", "wc", "sed", "awk", "echo", "find", "sort", "uniq", "cut",
         "pwd", "true", "printf", "tr", "nl", "less", "diff", "test", "[", "for", "do", "done", "if", "then",
         "fi", "jq", "xargs")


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


def main():
    transcripts, runs, table, out = sys.argv[1:5]
    rows = [line.rstrip("\n").split("\t") for line in open(table) if line.strip()]
    tokens = {}
    flagged = []
    for agent, run in rows:
        run_dir = os.path.realpath(os.path.join(runs, run))
        accepted = {run_dir, run_dir.replace("/private", "", 1)}
        first = last = None
        output_sum = turns = tools = spawned = 0
        outside = set()
        programs = set()
        read = set()
        requests = {}
        for line in open(os.path.join(transcripts, agent + ".output")):
            try:
                entry = json.loads(line)
            except ValueError:
                continue
            message = entry.get("message")
            if not isinstance(message, dict):
                continue
            usage = message.get("usage")
            if usage and message.get("role") == "assistant":
                # One request is written once per block of its reply, each
                # time with the request's usage: the last one written counts.
                requests[message.get("id") or len(requests)] = usage
            content = message.get("content")
            if not isinstance(content, list):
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
                for path in re.findall(r'(/(?:private/tmp|tmp|Users|var|etc|usr|opt|home)[^\s"\'\\\)\;\|<>,]*)', blob):
                    path = path.rstrip(".:")
                    if not any(path.startswith(prefix) for prefix in accepted):
                        outside.add(path)
                if "_private" in blob or "../" in blob:
                    outside.add("relative or private: " + blob[:160])
                if name == "Read":
                    path = os.path.realpath(arguments.get("file_path", ""))
                    if path.startswith(run_dir) and os.path.isfile(path):
                        read.add(path)
                if name == "Bash":
                    command = arguments.get("command", "")
                    for words in commands_of(command):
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
        tokens[run] = {"final_context": last, "first_input": first, "output_sum": output_sum, "turns": turns,
                       "tool_uses": tools, "files_read": len(read),
                       "read_bytes": sum(os.path.getsize(path) for path in read)}
        if outside or spawned or programs:
            flagged.append((run, agent, sorted(outside)[:6], spawned, sorted(programs)))
    with open(out, "w") as handle:
        json.dump(tokens, handle, indent=1, sort_keys=True)
    print("runs audited: %d | flagged: %d" % (len(rows), len(flagged)))
    for run, agent, outside, spawned, programs in flagged:
        print(" FLAG %s (%s) | spawned agents: %d | programs: %s | outside: %s" % (run, agent, spawned, programs, outside))
    return 0


if __name__ == "__main__":
    sys.exit(main())
