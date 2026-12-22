"""Where the seed and the compiler built from the current sources differ on
purpose (docs/design/retire-c-front-end.md, section 6.2).

The seed is an older build of the same compiler. `bone_seed` is `bone` with
the seed embedded in place of the current compiler, so running the tests
with it compares two compilers that differ by every change since the seed
was made. Where a change is meant to make them differ, seed-differs.txt
says so, one line each:

    programs CASE: REASON          a case of tests/programs (run.py)
    TREE UNIT: REASON              a unit of a tree of corpus.py
                                   (seed_diagnostics.py)

scripts/update-seed.sh empties it: a new seed agrees with the sources.
"""

import os

PATH = os.path.join(os.path.dirname(os.path.abspath(__file__)), "seed-differs.txt")


def read(kind):
    """The names listed under kind, "programs" or a tree."""
    named = set()
    with open(PATH, encoding="utf-8") as handle:
        for number, line in enumerate(handle, 1):
            if not line.strip() or line.startswith("#"):
                continue
            entry, colon, reason = line.partition(":")
            if not colon or not reason.strip() or len(entry.split()) != 2:
                raise SystemExit(f"{PATH}:{number}: expected 'programs CASE: REASON' or 'TREE UNIT: REASON'")
            found, name = entry.split()
            if found == kind:
                named.add(name)
    return named


def judge(kind, differing):
    """The failures for the names of a kind on which the two compilers
    differ, a list, that are not listed; notes the listed ones that no
    longer do."""
    listed = read(kind)
    stale = sorted(listed - set(differing))
    if stale:
        print(f"{kind}: listed in seed-differs.txt but alike: {', '.join(stale)}")
    return [f"{kind} {name}: the seed and the compiler differ; when that is meant, say why in tests/seed-differs.txt"
            for name in differing if name not in listed]
