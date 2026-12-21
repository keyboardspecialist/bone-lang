#!/usr/bin/env python3
"""The functions `bone diff` runs leave nothing out.

    selection.py --bone PATH [--jobs N]

For each of the twenty recorded changes of the third contract-review
experiment (experiments/contract-review-3), prints whether `bone diff` of the
package before and after the change, which runs only the functions that reach
a change and at most 100 of them, gives the same report, byte for byte, as
`bone diff --every-function`, which runs them all. Exits with 1 when one
differs, and shows the two reports.

The packages were written for an older compiler; both versions are brought up
to date by inserting `inout` where the compiler asks for it, as
experiments/report_size.py does. Too slow for the fast suite: CI runs it
after the suite. Standard library only.
"""

import argparse
import concurrent.futures
import difflib
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
EXPERIMENT = REPO / "experiments" / "contract-review-3"
sys.path.insert(0, str(REPO / "experiments"))
import report_size  # noqa: E402


def compared(bone, package, change):
    scratch = Path(tempfile.mkdtemp(prefix="bone-selection-"))
    try:
        for side in ("before", "after"):
            report_size.copy_sources(EXPERIMENT / "packages" / package, scratch / side)
        subprocess.run(["patch", "-p1", "-s", "--no-backup-if-mismatch", "-i", str(change / "change.diff")],
                       cwd=scratch / "after", check=True)
        for side in ("before", "after"):
            report_size.add_inout(bone, scratch / side)
        reports = []
        for options in ([], ["--every-function"]):
            done = subprocess.run([bone, "diff", *options, "before", "after"], cwd=scratch,
                                  capture_output=True, text=True)
            reports.append((done.returncode, done.stdout, done.stderr))
        return reports
    finally:
        shutil.rmtree(scratch, ignore_errors=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--bone", required=True)
    parser.add_argument("--jobs", type=int, default=4)
    args = parser.parse_args()
    bone = str(Path(args.bone).resolve())
    changes = [(package.name, change) for package in sorted((EXPERIMENT / "changes").iterdir())
               for change in sorted(package.iterdir())]
    failed = 0
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        results = pool.map(lambda item: compared(bone, *item), changes)
        for (package, change), (selected, every) in zip(changes, results):
            label = "%s %s" % (package, change.name)
            if selected != every or selected[0] != 0 or selected[2] != "":
                failed += 1
                print("%s: DIFFERENT" % label)
                print("".join(difflib.unified_diff(selected[1].splitlines(True) + [selected[2]],
                                                   every[1].splitlines(True) + [every[2]],
                                                   "selected", "every function")))
            else:
                print("%s: same report" % label)
    print("%d of %d changes give another report with every function run" % (failed, len(changes)))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
