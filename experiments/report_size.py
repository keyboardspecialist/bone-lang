#!/usr/bin/env python3
"""Bytes of a `bone diff` report against bytes of the text diff it describes.

    report_size.py --bone NAME=PATH [--bone NAME=PATH ...] [--jobs N] [--keep DIR]

For every recorded change of the two review experiments (the twenty changes
of contract-review, applied from their change.diff, and the eighteen review
changes of contract-view-pilot, whose after/ directories are recorded), prints
a Markdown table: the bytes of `diff -ruN before after` (file timestamps
dropped, as the experiments gave it to reviewers) and the bytes of `bone diff
before after` for each compiler named, with the report's size as a fraction
of the diff's. With --keep, the reports and diffs are written to DIR.

The packages were written for an older compiler, which did not ask for
`inout` at the call site of an inout parameter. Before running `bone diff`,
both versions of a package are brought up to date by inserting `inout` where
the compiler asks for it; the text diff is of the files as recorded.

Standard library only; not part of the build.
"""

import argparse
import concurrent.futures
import re
import shutil
import statistics
import subprocess
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
REVIEW = HERE / "contract-review"
PILOT = HERE / "contract-view-pilot"


def changes():
    """(label, before directory, after directory or None, diff file or None)."""
    found = []
    for package in sorted(p for p in (REVIEW / "changes").iterdir() if p.is_dir()):
        for change in sorted(p for p in package.iterdir() if p.is_dir()):
            found.append(("%s %s" % (package.name, change.name), REVIEW / "packages" / package.name,
                          None, change / "change.diff"))
    for package in sorted(p for p in (PILOT / "tasks").iterdir() if p.is_dir()):
        for review in sorted(p for p in (package / "reviews").iterdir() if p.is_dir()):
            found.append(("%s %s" % (package.name, review.name), PILOT / "packages" / package.name,
                          review / "after", None))
    return found


def copy_sources(source, destination):
    for path in sorted(Path(source).rglob("*.bone")):
        target = destination / path.relative_to(source)
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(path, target)


def add_inout(bone, package):
    """Inserts `inout` where the compiler says an argument must be written so."""
    pattern = re.compile(r"^\./(\S+?):(\d+):(\d+): error\[BONE-TYPE-039\]", re.M)
    for _ in range(10):
        done = subprocess.run([bone, "check", "."], cwd=package, capture_output=True, text=True)
        places = sorted(set(pattern.findall(done.stdout + done.stderr)))
        if not places:
            return
        by_file = {}
        for name, line, column in places:
            by_file.setdefault(name, []).append((int(line), int(column)))
        for name, spots in by_file.items():
            lines = (package / name).read_text().split("\n")
            for line, column in sorted(spots, reverse=True):
                text = lines[line - 1]
                lines[line - 1] = text[:column - 1] + "inout " + text[column - 1:]
            (package / name).write_text("\n".join(lines))


def measure(change, bones, keep):
    label, before, after, diff_file = change
    scratch = Path(tempfile.mkdtemp(prefix="bone-report-size-"))
    try:
        copy_sources(before, scratch / "before")
        if after is not None:
            copy_sources(after, scratch / "after")
        else:
            copy_sources(before, scratch / "after")
            subprocess.run(["patch", "-p1", "-s", "--no-backup-if-mismatch", "-i", str(diff_file)],
                           cwd=scratch / "after", check=True)
        done = subprocess.run(["diff", "-ruN", "before", "after"], cwd=scratch, capture_output=True, text=True)
        text_diff = re.sub(r"^((?:---|\+\+\+) \S+)\t.*$", r"\1", done.stdout, flags=re.M)
        if keep:
            (keep / (label.replace(" ", "-") + ".diff")).write_text(text_diff)
        row = {"change": label, "diff": len(text_diff.encode("utf-8")), "reports": {}}
        for name, bone in bones:
            work = scratch / ("with-" + name)
            copy_sources(scratch / "before", work / "before")
            copy_sources(scratch / "after", work / "after")
            add_inout(bone, work / "before")
            add_inout(bone, work / "after")
            done = subprocess.run([bone, "diff", "before", "after"], cwd=work, capture_output=True, text=True)
            if done.returncode != 0:
                raise RuntimeError("%s: bone diff (%s) failed: %s" % (label, name, done.stderr))
            if keep:
                (keep / ("%s.%s.txt" % (label.replace(" ", "-"), name))).write_text(done.stdout)
            row["reports"][name] = len(done.stdout.encode("utf-8"))
        return row
    finally:
        shutil.rmtree(scratch, ignore_errors=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--bone", action="append", required=True, help="NAME=PATH of a bone compiler")
    parser.add_argument("--jobs", type=int, default=8)
    parser.add_argument("--keep")
    args = parser.parse_args()
    bones = []
    for item in args.bone:
        name, _, path = item.partition("=")
        bones.append((name, str(Path(path).resolve())))
    keep = Path(args.keep).resolve() if args.keep else None
    if keep:
        keep.mkdir(parents=True, exist_ok=True)
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        rows = list(pool.map(lambda change: measure(change, bones, keep), changes()))
    names = [name for name, _ in bones]
    print("| Change | Diff bytes | " + " | ".join("%s bytes | %s / diff" % (n, n) for n in names) + " |")
    print("| --- | ---: | " + " | ".join("---: | ---:" for _ in names) + " |")
    for row in rows:
        cells = []
        for name in names:
            cells.append("%d | %.2f" % (row["reports"][name], row["reports"][name] / row["diff"]))
        print("| %s | %d | %s |" % (row["change"], row["diff"], " | ".join(cells)))
    total = sum(row["diff"] for row in rows)
    cells = []
    for name in names:
        size = sum(row["reports"][name] for row in rows)
        cells.append("%d | %.2f" % (size, size / total))
    print("| **total** | %d | %s |" % (total, " | ".join(cells)))
    cells = []
    for name in names:
        ratios = [row["reports"][name] / row["diff"] for row in rows]
        smaller = sum(1 for ratio in ratios if ratio < 1)
        cells.append("%d smaller | %.2f" % (smaller, statistics.median(ratios)))
    print("| **median ratio** (%d changes) | | %s |" % (len(rows), " | ".join(cells)))


if __name__ == "__main__":
    main()
