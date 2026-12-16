#!/usr/bin/env python3
"""Writes a change as a unified diff from the package to a changed copy of it.

    mkchange.py PACKAGE CHANGED_DIRECTORY OUT.diff

PACKAGE is `billing` or `dispatch` (the packages of
experiments/contract-review-3); CHANGED_DIRECTORY is a full copy of the
package with the change made. The diff is the one establish.py and prepare.py
apply with `patch -p1`.
"""

import sys

import review


def main():
    if len(sys.argv) != 4 or sys.argv[1] not in review.PACKAGES:
        sys.stderr.write(__doc__)
        return 2
    text = review.text_diff(review.package_dir(sys.argv[1]), sys.argv[2])
    if not text:
        sys.stderr.write("the directories do not differ\n")
        return 1
    review.write_text(sys.argv[3], text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
