#!/usr/bin/env python3
"""Runs a package's visible and hidden tests in a scratch copy.

    run_hidden.py [--bone PATH] PACKAGE_NAME [--dir DIR] [--maintenance ID] [--pristine-tests]

Copies DIR (default: packages/PACKAGE_NAME) to a scratch directory, adds
hidden/PACKAGE_NAME/hidden_tests.bone (and, with --maintenance, the task's
maintenance_tests.bone), and runs `bone check` and `bone test` there. The
package under packages/ is never modified. Exit status 0 when everything
passes, 1 otherwise.
"""

import argparse
import json
import sys

import bonepilot


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("package", choices=bonepilot.PACKAGES)
    parser.add_argument("--bone")
    parser.add_argument("--dir", help="package directory to test (default: the pristine package)")
    parser.add_argument("--maintenance", help="also run this maintenance task's hidden tests")
    parser.add_argument("--pristine-tests", action="store_true", help="restore the pristine visible tests first")
    args = parser.parse_args()
    bone = bonepilot.find_bone(args.bone)
    directory = args.dir or bonepilot.package_dir(args.package)
    hidden = [bonepilot.hidden_dir(args.package) / bonepilot.HIDDEN_TESTS]
    if args.maintenance:
        hidden.append(bonepilot.hidden_dir(args.package) / "maintenance" / args.maintenance / bonepilot.MAINTENANCE_TESTS)
    pristine = bonepilot.package_dir(args.package) / bonepilot.VISIBLE_TESTS if args.pristine_tests else None
    outcome = bonepilot.evaluate(bone, directory, hidden, pristine)
    json.dump(outcome, sys.stdout, indent=2)
    sys.stdout.write("\n")
    return 0 if outcome["all_ok"] else 1


if __name__ == "__main__":
    sys.exit(main())
