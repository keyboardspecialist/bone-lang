#!/usr/bin/env python3
"""Checks the type checker in compiler/ against the C compiler.

    compiler_typecheck.py --bone build/bone [--wasm]

The Bone type checker checks every Bone file of the program corpus, the
examples, the prelude and compiler/ itself, each on its own as `bone check
FILE` takes it, and every directory of the corpus and the examples that
holds Bone files, and compiler/, as `bone check DIRECTORY` takes it; then
the same units altered four ways, so that more of them are rejected. Units
the C compiler does not resolve are left to compiler_resolver.py. For the
others:

(a) when the C type checker reports nothing, whatever later phases report,
    the Bone one must report nothing either;
(b) when every error the C type checker reports is in the scope of the Bone
    one (see OUT_OF_SCOPE), the Bone one must report the same errors, all of
    them and in order, in file, line, column, code and message;
(c) the rest are counted, and so are those of them where the Bone errors
    are the C errors without the ones out of scope.

For every package the C compiler checks without errors, the type the Bone
checker gives each expression and each local outside the prelude must be
the one `bone inspect` lists. Then the effect checker on the corpus (see
compare_effects). The program runs in WebAssembly with --wasm, else in the
interpreter; the counts and the time it takes are printed.
"""

import argparse
import collections
import json
import os
import subprocess
import sys
import tempfile
import time

import compiler_resolver as resolver

ROOT = resolver.ROOT
PACKAGE = resolver.PACKAGE

# Messages of codes that later phases report too, as the type checker words
# them (src/typecheck.c).
SHARED = {
    "BONE-EFFECT-001": ("pure cannot have an effect argument", "duplicate effect in function type row",
                        "pure cannot be combined with other effects"),
    "BONE-EFFECT-010": ("static authority is unavailable in callback function types",
                        "callback effects require an explicit lexical capability authority"),
    "BONE-CONTRACT-001": ("loop invariant must have type Bool", "loop decreases expression must have type Int64",
                          "decreases expression must have type Int64", "contract predicate must have type Bool"),
    "BONE-CONTRACT-003": ("result is unavailable in this contract condition",
                          "old(result) is not a valid entry-state snapshot",
                          "old is only available in postconditions", "nested old expressions are not allowed"),
}

# What the C type checker reports that later stages of the port take on:
# nothing since stage 3.
OUT_OF_SCOPE_MESSAGES = {}
OUT_OF_SCOPE_CODES = ()


def retyped(text):
    """text with its first Int64 written Bool."""
    return text.replace(b"Int64", b"Bool", 1)


def quoted(text):
    """text with its first `true` a text."""
    return text.replace(b"true", b'"true"', 1)


def without_last_arm(text):
    """text without the last arm of its first `match` whose arms each take
    one line, so that the match may no longer be exhaustive."""
    lines = text.split(b"\n")
    for index, line in enumerate(lines):
        stripped = line.lstrip()
        if not line.endswith(b"{") or b"match " not in line or stripped.startswith(b"//"):
            continue
        indent = line[:len(line) - len(stripped)]
        end = index + 1
        while end < len(lines) and lines[end] != indent + b"}" and lines[end].startswith(indent + b"    "):
            end += 1
        arms = lines[index + 1:end]
        if end < len(lines) and len(arms) > 1 and all(arm.startswith(indent + b"    ") and not arm.startswith(
                indent + b"     ") and b"=>" in arm for arm in arms):
            return b"\n".join(lines[:end - 1] + lines[end:])
    return text


def from_type_checker(diagnostic):
    code = diagnostic["code"]
    message = diagnostic["message"]
    if code in SHARED:
        return message.startswith(SHARED[code])
    if code == "BONE-RESOLVE-002":
        return message.startswith("unresolved name: a bare name")
    if code == "BONE-PARSE-016":
        return message.startswith("a type name is not an alternative")
    if code == "BONE-MATCH-003":
        return not message.startswith("every alternative binds the same names")
    if code == "BONE-TYPE-043":
        return False
    return code.startswith(("BONE-TYPE-", "BONE-MATCH-", "BONE-FAIL-", "BONE-AUTHORITY-", "BONE-ENTRY-003",
                            "BONE-INTERNAL-003"))


def in_scope(diagnostic):
    code = diagnostic["code"]
    if code in OUT_OF_SCOPE_CODES:
        return False
    return not diagnostic["message"].startswith(OUT_OF_SCOPE_MESSAGES.get(code, ()))


def in_c(bone, root, unit):
    """What the C type checker reports for unit: None when it does not get
    there, else its errors as (description, in scope); whether it stopped at
    its limit of 256 diagnostics, and so reports only the first; and whether
    the C compiler checks unit without errors."""
    done = subprocess.run([bone, "check", "--diagnostic-format=json", unit], capture_output=True, cwd=root)
    lines = done.stdout.decode().splitlines()
    data = json.loads(lines[0])
    limited = len(lines) > 1 and "diagnostic limit exceeded" in lines[1]
    if isinstance(data, dict):
        return None, False, False
    errors = [d for d in data if d["severity"] == "error"]
    if any(resolver.from_loader(d) or resolver.from_resolver(d) for d in errors):
        return None, False, False
    typing = [(resolver.describe(d), in_scope(d)) for d in errors if from_type_checker(d)]
    return typing, limited, done.returncode == 0


def in_bone(bone, wasm, root, units, typed):
    """The Bone type checker's errors for each unit it gets to, the types it
    gives when asked for, and the time it takes."""
    results = {}
    found = {}
    elapsed = 0.0
    for first in range(0, len(units), 250):
        command = [bone, "run"] + (["--wasm"] if wasm else []) + [
            PACKAGE, "--dir=source=" + root, "--dir=prelude=" + os.path.join(ROOT, "src"), "--",
            "--typed" if typed else "--types"] + units[first:first + 250]
        start = time.monotonic()
        done = subprocess.run(command, capture_output=True)
        elapsed += time.monotonic() - start
        if done.returncode != 0:
            raise RuntimeError(f"bone run compiler exited with {done.returncode}: "
                               f"{done.stderr.decode(errors='replace')[-4000:]}")
        lines = done.stdout.decode().split("\n")
        at = 0
        while at < len(lines) and lines[at]:
            _, unit, verdict, *rest = lines[at].split(" ", 3)
            at += 1
            if verdict == "load":
                continue
            count = int(rest[0])
            listed = lines[at:at + count]
            at += count
            if verdict == "types":
                results[unit] = listed
            elif verdict == "typed":
                found[unit] = listed
    return results, found, elapsed


def inspected(bone, root, unit):
    """The types `bone inspect` lists for unit outside the prelude, as the
    Bone checker prints them: expressions by span, each with the types the
    C compiler gives expressions of that span, and locals."""
    done = subprocess.run([bone, "inspect", unit], capture_output=True, cwd=root)
    artifacts = json.loads(done.stdout)["artifacts"]
    syntax = artifacts["syntax"]
    hir = artifacts["hir"]
    types = artifacts["types"]

    def place(span):
        return f"{span['file']} {span['start']}"

    declared = {}
    for definition in hir["definitions"]:
        index = int(definition["syntaxDeclaration"].split(":")[1])
        declared[definition["semanticId"]] = place(syntax["declarations"][index]["span"])
    applications = {application["id"]: application for application in types["applications"]}
    signatures = {signature["id"]: signature for signature in types["functionSignatures"]}
    within = {}
    counts = collections.Counter()
    for variant in types["variants"]:
        within[variant["id"]] = counts[variant["owner"]]
        counts[variant["owner"]] += 1
    constructors = types["variantConstructors"]

    def spell(ty):
        kind = ty["kind"]
        reference = ty["snapshotRef"]
        simple = {"unknown": "?", "error": "!", "int64": "Int64", "bool": "Bool", "text": "Text", "unit": "()",
                  "never": "Never", "parameter": "parameter", "capability_operation": "operation",
                  "trait_method": "method"}
        if kind in simple:
            return simple[kind]
        if kind == "nominal":
            return "{" + declared[ty["definition"]] + "}"
        if kind == "self":
            return "Self {" + declared[ty["definition"]] + "}"
        if kind == "function":
            return "function {" + declared[ty["definition"]] + "}"
        if kind == "application":
            application = applications[reference]
            arguments = ", ".join(spell(argument) for argument in application["arguments"])
            if application["constructor"] == "tuple":
                return "(" + arguments + ")"
            return "{" + declared[application["definition"]] + "}<" + arguments + ">"
        if kind == "function_signature":
            signature = signatures[reference]
            return ("function(" + ", ".join(spell(parameter) for parameter in signature["parameters"]) + ") -> "
                    + spell(signature["result"]))
        if kind == "variant":
            constructor = constructors[int(reference.split(":")[1])]
            return f"variant {within['variant:' + str(constructor['variantIndex'])]} of {spell(constructor['owner'])}"
        return kind

    expressions = collections.defaultdict(set)
    spans = {expression["id"]: expression["span"] for expression in syntax["expressions"]}
    for entry in types["expressions"]:
        span = spans[entry["subject"]]
        if span["file"] == "<prelude>":
            continue
        expressions[(span["file"], span["start"], span["end"])].add(spell(entry["type"]))
    locals_ = []
    by_id = {local["id"]: local for local in hir["locals"]}
    for entry in types["locals"]:
        local = by_id[entry["subject"]]
        if local["owner"] not in declared or declared[local["owner"]].startswith("<prelude>"):
            continue
        locals_.append(f"local {local['kind']} {local['name']} {declared[local['owner']]} {spell(entry['type'])}")
    return expressions, sorted(locals_)


def types_differ(wanted, found, counts):
    """How the types the Bone checker printed differ from those `bone
    inspect` lists; empty when they agree. Counts the expressions and locals
    compared."""
    expressions, locals_ = wanted
    have = {}
    have_locals = []
    for line in found:
        if line.startswith("expression "):
            _, file, start, end, spelled = line.split(" ", 4)
            have[(file, int(start), int(end))] = spelled
        else:
            have_locals.append(line)
    differences = []
    for key, spelled in sorted(expressions.items()):
        # An empty span is a unit the C parser supplies, as for an `if`
        # without `else`; the Bone parser leaves it out.
        if key[1] == key[2] or ("?" in spelled and key not in have):
            continue
        counts["expressions"] += 1
        if have.get(key) not in spelled:
            differences.append(f"expression {key}: C {sorted(spelled)}, Bone {have.get(key)}")
    counts["locals"] += len(locals_)
    if sorted(have_locals) != locals_:
        only_c = sorted((collections.Counter(locals_) - collections.Counter(have_locals)).elements())
        only_bone = sorted((collections.Counter(have_locals) - collections.Counter(locals_)).elements())
        differences.append(f"locals: only in C {only_c[:5]}, only in Bone {only_bone[:5]}")
    return differences


def compare(bone, wasm, root, label, typed):
    """Compares the two type checkers on every unit below root; the
    failures and the counts."""
    failures = []
    totals = collections.Counter()
    for kind, units, listing in [("files", resolver.files(root), False),
                                 ("packages", resolver.packages(root), typed)]:
        got, found, elapsed = in_bone(bone, wasm, root, units, listing)
        counts = collections.Counter()
        for unit in units:
            expected, limited, checks = in_c(bone, root, unit)
            if expected is None:
                counts["unresolved"] += 1
                continue
            result = got.get(unit)
            if limited and result is not None:
                result = result[:len(expected)]
            if result is None:
                failures.append(f"{label} {unit}: the Bone resolver stopped it")
                continue
            wanted = [description for description, _ in expected]
            if not expected:
                counts["accepted"] += 1
                if result:
                    failures.append(f"{label} {unit}: C accepts it, Bone reports\n  " + "\n  ".join(result[:10]))
                else:
                    counts["accepted alike"] += 1
            elif all(scoped for _, scoped in expected):
                counts["in scope"] += 1
                if result == wanted:
                    counts["in scope alike"] += 1
                else:
                    failures.append(f"{label} {unit}:\n  C: {wanted!r:.3000}\n  Bone: {result!r:.3000}")
            else:
                counts["out of scope"] += 1
                if result == [description for description, scoped in expected if scoped]:
                    counts["out of scope alike"] += 1
            if listing and checks:
                counts["typed"] += 1
                differences = types_differ(inspected(bone, root, unit), found.get(unit, []), counts)
                if differences:
                    failures.append(f"{label} {unit}: types differ\n  " + "\n  ".join(differences[:10]))
                else:
                    counts["typed alike"] += 1
        print(f"{label} {kind}: {len(units)} units, {counts['unresolved']} not resolved; "
              f"(a) {counts['accepted alike']}/{counts['accepted']} accepted alike; "
              f"(b) {counts['in scope alike']}/{counts['in scope']} rejected alike; "
              f"(c) {counts['out of scope']} with errors out of scope, {counts['out of scope alike']} of them "
              f"alike in scope" + (f"; types alike in {counts['typed alike']}/{counts['typed']} packages, "
                                   f"{counts['expressions']} expressions and {counts['locals']} locals"
                                   if listing else "") + f"; {elapsed:.2f} s")
        totals.update(counts)
    return failures, totals


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--bone", required=True)
    parser.add_argument("--wasm", action="store_true")
    options = parser.parse_args()
    bone = os.path.abspath(options.bone)

    print("wasm" if options.wasm else "interpreter")
    failures, totals = compare(bone, options.wasm, ROOT, "corpus", True)
    for label, change in [("unimported", resolver.without_import), ("retyped", retyped), ("quoted", quoted),
                          ("armless", without_last_arm)]:
        with tempfile.TemporaryDirectory() as directory:
            resolver.altered(directory, change)
            more, counts = compare(bone, options.wasm, directory, label, False)
            failures += more
            totals.update(counts)
    print(f"total: (a) {totals['accepted alike']}/{totals['accepted']}, (b) {totals['in scope alike']}/"
          f"{totals['in scope']}, (c) {totals['out of scope']}, types {totals['typed alike']}/{totals['typed']}")
    failures += compare_effects(bone, options.wasm)
    for failure in failures:
        print(failure, file=sys.stderr)
    return 1 if failures else 0


# The effect checker (src/effectcheck.c) runs once the types check. Of the
# BONE-EFFECT-010 errors it reports, only these are its own: the others come
# from validating guards as contract predicates (src/contract.c).
EFFECT_CHECKER_010 = ("effect requires an explicit lexical capability authority",
                      "static authority is unavailable; use a lexical capability parameter")


def compare_effects(bone, wasm):
    """Compares the Bone effect checker with the C one on every unit of the
    corpus whose types check: the same effect errors in order, and for every
    package the C compiler accepts, the same row for each function, lambda
    and test outside the prelude as `bone inspect` lists. The compiler is
    built once; the C runs go in parallel. Returns the failures."""
    from concurrent.futures import ThreadPoolExecutor

    def effect_error(diagnostic):
        code = diagnostic["code"]
        return (code.startswith("BONE-EFFECT-") and not from_type_checker(diagnostic)
                and (code != "BONE-EFFECT-010" or diagnostic["message"] in EFFECT_CHECKER_010))

    def in_c(unit, rows):
        done = subprocess.run([bone, "check", "--diagnostic-format=json", unit], capture_output=True, cwd=ROOT)
        data = json.loads(done.stdout.decode().splitlines()[0])
        if isinstance(data, dict):
            return None
        errors = [d for d in data if d["severity"] == "error"]
        if any(resolver.from_loader(d) or resolver.from_resolver(d) or from_type_checker(d) for d in errors):
            return None
        return [resolver.describe(d) for d in errors if effect_error(d)], c_rows(unit) if rows and not errors else None

    def c_rows(unit):
        inspected_unit = subprocess.run([bone, "inspect", unit], capture_output=True, cwd=ROOT)
        artifacts = json.loads(inspected_unit.stdout)["artifacts"]
        declared = {}
        for definition in artifacts["hir"]["definitions"]:
            span = artifacts["syntax"]["declarations"][int(definition["syntaxDeclaration"].split(":")[1])]["span"]
            declared[definition["semanticId"]] = f"{span['file']} {span['start']}"
        applications = {application["id"]: application for application in artifacts["types"]["applications"]}

        def spell(ty):
            simple = {"int64": "Int64", "bool": "Bool", "text": "Text", "unit": "()"}
            if ty["kind"] in simple:
                return simple[ty["kind"]]
            if ty["kind"] == "nominal":
                return "{" + declared[ty["definition"]] + "}"
            application = applications[ty["snapshotRef"]]
            arguments = ", ".join(spell(argument) for argument in application["arguments"])
            if application["constructor"] == "tuple":
                return "(" + arguments + ")"
            return "{" + declared[application["definition"]] + "}<" + arguments + ">"

        lines = []
        for row in artifacts["effects"]["rows"]:
            place = declared.get(row["owner"], "<prelude>")
            if row["ownerKind"] != "function" or place.startswith("<prelude>"):
                continue
            line = (f"row {place} {'inferred' if row['inferred'] else 'declared'} "
                    f"{'closed' if row['rowTail'] is None else 'open'}")
            for atom in row["atoms"]:
                authority = atom["authority"]
                line += "; " + ("fails " + spell(atom["error"]) if authority["kind"] == "error" else
                                f"{atom['name']} {authority['kind']}" + (f" {authority['parameter']}"
                                                                         if authority["parameter"] else ""))
            lines.append(line)
        return sorted(lines)

    with tempfile.TemporaryDirectory() as directory:
        program = [PACKAGE]
        if wasm:
            program = [os.path.join(directory, "compiler.wasm")]
            subprocess.run([bone, "build", PACKAGE, "-o", program[0]], check=True, capture_output=True)

        def in_bone(units):
            done = subprocess.run([bone, "run"] + program + ["--dir=source=" + ROOT,
                                  "--dir=prelude=" + os.path.join(ROOT, "src"), "--", "--effects"] + units,
                                  capture_output=True)
            if done.returncode != 0:
                raise RuntimeError(f"bone run compiler exited with {done.returncode}: "
                                   f"{done.stderr.decode(errors='replace')[-4000:]}")
            found = collections.defaultdict(dict)
            lines = done.stdout.decode().split("\n")
            at = 0
            while at < len(lines) and lines[at]:
                _, unit, verdict, *rest = lines[at].split(" ", 3)
                count = 0 if verdict == "load" else int(rest[0])
                found[unit][verdict] = lines[at + 1:at + 1 + count]
                at += 1 + count
            return found

        units = [(unit, False) for unit in resolver.files(ROOT)] + [(unit, True) for unit in resolver.packages(ROOT)]
        start = time.monotonic()
        with ThreadPoolExecutor(os.cpu_count()) as pool:
            got = {}
            for found in pool.map(in_bone, [[unit for unit, _ in units[first:first + 100]]
                                            for first in range(0, len(units), 100)]):
                got.update(found)
            expected = list(pool.map(lambda unit: in_c(*unit), units))
    failures = []
    counts = collections.Counter()
    for (unit, _), wanted in zip(units, expected):
        if wanted is None:
            continue
        errors, rows = wanted
        counts["checked"] += 1
        counts["rejected"] += bool(errors)
        if got[unit].get("effects") != errors:
            failures.append(f"effects {unit}:\n  C: {errors!r:.3000}\n  Bone: {got[unit].get('effects')!r:.3000}")
        elif errors:
            counts["rejected alike"] += 1
        if rows is not None:
            counts["rows"] += len(rows)
            if sorted(got[unit].get("rows", [])) != rows:
                have = set(got[unit].get("rows", []))
                failures.append(f"effect rows {unit}: only in C {sorted(set(rows) - have)[:5]}, "
                                f"only in Bone {sorted(have - set(rows))[:5]}")
            else:
                counts["packages alike"] += 1
    print(f"effects: {counts['checked']} units whose types check, {counts['rejected alike']}/{counts['rejected']} "
          f"rejected alike; rows alike in {counts['packages alike']} packages, {counts['rows']} rows; "
          f"{time.monotonic() - start:.2f} s")
    return failures


if __name__ == "__main__":
    sys.exit(main())
