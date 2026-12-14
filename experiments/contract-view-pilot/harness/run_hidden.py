#!/usr/bin/env python3
"""Runs a package's visible and hidden tests in a scratch copy.

    run_hidden.py [--sol PATH] PACKAGE_NAME [--dir DIR] [--maintenance ID] [--pristine-tests]

Copies DIR (default: packages/PACKAGE_NAME) to a scratch directory, adds
hidden/PACKAGE_NAME/hidden_tests.sol (and, with --maintenance, the task's
maintenance_tests.sol), and runs `sol check` and `sol test` there. The
package under packages/ is never modified. Exit status 0 when everything
passes, 1 otherwise.
"""

import argparse
import json
import sys

import solpilot


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("package", choices=solpilot.PACKAGES)
    parser.add_argument("--sol")
    parser.add_argument("--dir", help="package directory to test (default: the pristine package)")
    parser.add_argument("--maintenance", help="also run this maintenance task's hidden tests")
    parser.add_argument("--pristine-tests", action="store_true", help="restore the pristine visible tests first")
    args = parser.parse_args()
    sol = solpilot.find_sol(args.sol)
    directory = args.dir or solpilot.package_dir(args.package)
    hidden = [solpilot.hidden_dir(args.package) / solpilot.HIDDEN_TESTS]
    if args.maintenance:
        hidden.append(solpilot.hidden_dir(args.package) / "maintenance" / args.maintenance / solpilot.MAINTENANCE_TESTS)
    pristine = solpilot.package_dir(args.package) / solpilot.VISIBLE_TESTS if args.pristine_tests else None
    outcome = solpilot.evaluate(sol, directory, hidden, pristine)
    json.dump(outcome, sys.stdout, indent=2)
    sys.stdout.write("\n")
    return 0 if outcome["all_ok"] else 1


if __name__ == "__main__":
    sys.exit(main())
