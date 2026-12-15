#!/usr/bin/env python3
"""Lists the runs prepared by prepare.py, for whoever launches the agents.

    runs.py RUNS [--pending] [--arm ARM] [--model MODEL]

Prints one line per run, in the manifest's order:

    run_id<TAB>model<TAB>path

`model` is the protocol's name for the subject model (`opus` or `haiku`) and
`path` the absolute path of the run directory. Each run is given to a fresh
agent of that model whose whole prompt is

    Your task is described in PATH/INSTRUCTIONS.md. Follow it. Work only inside PATH.

with PATH the run's path. `--pending` lists only the runs whose answer.json
holds no decision yet, so that an interrupted batch can be resumed; a run that
was started but not answered is then listed again and must not be started a
second time without recording it (PROTOCOL.md, Integrity).
"""

import argparse
import sys
from pathlib import Path

import review

PROMPT = "Your task is described in {path}/INSTRUCTIONS.md. Follow it. Work only inside {path}."


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("runs")
    parser.add_argument("--pending", action="store_true")
    parser.add_argument("--arm", choices=review.ARMS)
    parser.add_argument("--model", choices=review.MODELS)
    args = parser.parse_args()
    runs_dir = Path(args.runs).resolve()
    manifest = review.read_json(runs_dir / "manifest.json")
    if manifest.get("dry_run"):
        sys.stderr.write("note: a dry run (%s); never give these runs to subjects\n" % ", ".join(manifest["dry_run"]))
    for run in manifest["runs"]:
        if args.arm and run["arm"] != args.arm or args.model and run["model"] != args.model:
            continue
        path = runs_dir / run["dir"]
        if args.pending:
            try:
                answer = review.read_json(path / "answer.json")
            except (OSError, ValueError):
                answer = {}
            if str(answer.get("decision", "")).strip().lower() in ("approve", "reject"):
                continue
        print("%s\t%s\t%s" % (run["id"], run["model"], path))
    return 0


if __name__ == "__main__":
    sys.exit(main())
