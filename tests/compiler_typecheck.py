#!/usr/bin/env python3
"""The type checker in compiler/ against the C compiler: what
compiler_checks.py compares after type checking.

The Bone type checker checks every Bone file of the program corpus, the
examples, the prelude and compiler/ itself, each on its own as `bone check
FILE` takes it, and every directory of the corpus and the examples that
holds Bone files or a manifest, and compiler/, as `bone check DIRECTORY`
takes it; then the same units altered four ways, so that more of them are
rejected. Units the C compiler does not resolve are left to the resolver's
comparison (compiler_resolver.py). For the others:

(a) when the C type checker reports nothing, whatever later phases report,
    the Bone one must report nothing either;
(b) when every error the C type checker reports is in the scope of the Bone
    one (see OUT_OF_SCOPE), the Bone one must report the same errors, all of
    them and in order, in file, line, column, code and message;
(c) the rest are counted, and so are those of them where the Bone errors
    are the C errors without the ones out of scope.

For every package the C compiler checks without errors, the type the Bone
checker gives each expression and each local outside the prelude must be
the one `bone inspect` lists.

Where the types check, the boundary check (see compare_boundaries); on the
corpus as it is, the effect checker too (see compare_effects).
"""

import collections
import json

import compiler_resolver as resolver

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


def in_c(output, status):
    """What the C type checker reports for a unit, from the output and exit
    status of `bone check --diagnostic-format=json`: None when it does not
    get there, else its errors as (description, in scope); whether it
    stopped at its limit of 256 diagnostics, and so reports only the first;
    and whether the C compiler checks the unit without errors."""
    lines = output.decode().splitlines()
    data = json.loads(lines[0])
    limited = len(lines) > 1 and "diagnostic limit exceeded" in lines[1]
    if isinstance(data, dict):
        return None, False, False
    errors = [d for d in data if d["severity"] == "error"]
    if any(resolver.from_loader(d) or resolver.from_resolver(d) for d in errors):
        return None, False, False
    typing = [(resolver.describe(d), in_scope(d)) for d in errors if from_type_checker(d)]
    return typing, limited, status == 0


def inspected(artifacts):
    """The types `bone inspect` lists for a unit outside the prelude, as the
    Bone checker prints them: expressions by span, each with the types the
    C compiler gives expressions of that span, and locals."""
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


def compare(label, kind, units, bone, c, listing):
    """Compares the two type checkers on units, the files or the packages
    of a tree: bone maps each unit to the sections the Bone compiler printed
    for it, c to what the C compiler made of it (see compiler_checks.py).
    With listing, the types are compared too. Prints the counts; returns
    the failures and the counts."""
    failures = []
    counts = collections.Counter()
    for unit in units:
        expected, limited, checks = c[unit]["types"]
        if expected is None:
            counts["unresolved"] += 1
            continue
        sections = bone.get(unit) or {}
        result = sections.get("types")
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
            differences = types_differ(c[unit]["typed"], sections.get("typed", []), counts)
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
                               if listing else ""))
    return failures, counts


# The effect checker (src/effectcheck.c) runs once the types check; it
# checks guards and the bodies of quantifiers as contract predicates too, and
# reports what they break with the contract codes. Its own errors are those
# with effect codes; the others are compared with the contract checks'.


def bone_effects(found):
    """The errors of the Bone effect checker with an effect code, or None."""
    effects = found.get("effects")
    return None if effects is None else [e for e in effects if "error[BONE-CONTRACT-" not in e]


def bone_contracts(found):
    """The errors of the Bone contract checks, or, when the effect checker
    reported only predicates it checks, those."""
    effects = found.get("effects")
    if found.get("contracts") is None and effects and not bone_effects(found):
        return effects
    return found.get("contracts")


# The boundary check (src/boundary.c) runs once the types check, before the
# effect checker, which does not run when it reports anything. Its errors
# carry the manifest line they break as a second location, which the Bone
# compiler prints after ` | `.


def from_boundaries(diagnostic):
    return diagnostic["code"].startswith("BONE-BOUNDARY-")


def describe_bounded(diagnostic):
    """A boundary error as the Bone compiler prints it: the error, and its
    secondary location, if any."""
    second = [location for location in diagnostic["locations"] if location.get("role") == "secondary"]
    return resolver.describe(diagnostic) + "".join(
        f" | {location['file']}:{location['start']['line']}:{location['start']['column']}" for location in second)


def boundaries_in_c(output):
    """The errors of the C boundary check for a unit, from the output of
    `bone check --diagnostic-format=json`: None when its types do not
    check, else the errors in order."""
    data = json.loads(output.decode().splitlines()[0])
    if isinstance(data, dict):
        return None
    errors = [d for d in data if d["severity"] == "error"]
    if any(resolver.from_loader(d) or resolver.from_resolver(d) or from_type_checker(d) for d in errors):
        return None
    return [describe_bounded(d) for d in errors if from_boundaries(d)]


def compare_boundaries(label, kind, units, bone, c):
    """Compares the Bone boundary check with the C one on units whose types
    check: the same errors in order, with their second locations. The
    failures and the counts."""
    failures = []
    counts = collections.Counter()
    for unit in units:
        errors = c[unit]["boundaries"]
        if errors is None:
            continue
        found = bone.get(unit, {}).get("boundaries")
        counts["checked"] += 1
        counts["rejected"] += bool(errors)
        if found != errors:
            failures.append(f"{label} {unit}: boundaries\n  C: {errors!r:.3000}\n  Bone: {found!r:.3000}")
        elif errors:
            counts["rejected alike"] += 1
        else:
            counts["accepted alike"] += 1
    print(f"{label} {kind}: {counts['checked']} units whose types check, "
          f"{counts['accepted alike']}/{counts['checked'] - counts['rejected']} accepted alike, "
          f"{counts['rejected alike']}/{counts['rejected']} rejected alike")
    return failures, counts


def effects_in_c(output):
    """The errors of the C effect checker for a unit, from the output of
    `bone check --diagnostic-format=json`: None when its types or its
    boundaries do not check, else the errors in order."""
    data = json.loads(output.decode().splitlines()[0])
    if isinstance(data, dict):
        return None
    errors = [d for d in data if d["severity"] == "error"]
    if any(resolver.from_loader(d) or resolver.from_resolver(d) or from_type_checker(d) or from_boundaries(d)
           for d in errors):
        return None
    return [resolver.describe(d) for d in errors if d["code"].startswith("BONE-EFFECT-")]


def effect_rows(artifacts):
    """The effect row `bone inspect` lists for each function, lambda and
    test outside the prelude, as the Bone checker prints them: `row PLACE
    inferred|declared open|closed` and the atoms, sorted."""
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
            if authority["kind"] == "error":
                line += "; fails " + spell(atom["error"])
            else:
                line += f"; {atom['name']} {authority['kind']}" + (
                    f" {authority['parameter']}" if authority["parameter"] else "")
        lines.append(line)
    return sorted(lines)


def compare_effects(label, kind, units, bone, c, listing):
    """Compares the Bone effect checker with the C one on units whose types
    check: the same errors in order and, with listing, for every package
    the C compiler accepts, the same rows. The failures and the counts."""
    failures = []
    counts = collections.Counter()
    for unit in units:
        errors = c[unit]["effects"]
        if errors is None:
            continue
        found = bone.get(unit, {})
        counts["effects checked"] += 1
        counts["effects rejected"] += bool(errors)
        if bone_effects(found) != errors:
            failures.append(f"{label} {unit}: effects\n  C: {errors!r:.3000}\n  Bone: {found.get('effects')!r:.3000}")
        elif errors:
            counts["effects rejected alike"] += 1
        rows = c[unit].get("rows")
        if listing and rows is not None:
            counts["rows"] += len(rows)
            counts["row packages"] += 1
            have = sorted(found.get("rows", []))
            if have != rows:
                failures.append(f"{label} {unit}: effect rows differ\n  only in C {sorted(set(rows) - set(have))[:5]}"
                                f"\n  only in Bone {sorted(set(have) - set(rows))[:5]}")
            else:
                counts["row packages alike"] += 1
    print(f"{label} {kind}: {counts['effects checked']} units whose types check, "
          f"{counts['effects rejected alike']}/{counts['effects rejected']} rejected alike"
          + (f"; rows alike in {counts['row packages alike']}/{counts['row packages']} packages, "
             f"{counts['rows']} rows" if listing else ""))
    return failures, counts


# The contract checks (src/contract.c) run once the effects check. Later
# phases report BONE-CONTRACT-006 too, for recursion (src/ir_recursion.c),
# and BONE-CONTRACT-007 when its search reaches the compiler's limit.
LATER_CONTRACT_006 = ("a function that a contract calls back into", "a recursive function needs 'decreases'",
                      "lambdas that call each other in a cycle", "a refined type's predicate cannot lie on a cycle")


def contracts_in_c(output):
    """The errors of the C contract checks for a unit, from the output of
    `bone check --diagnostic-format=json`: None when its effects do not
    check, else the errors in order."""
    effects = effects_in_c(output)
    if effects is None or effects:
        return None
    data = json.loads(output.decode().splitlines()[0])
    return [resolver.describe(d) for d in data if d["severity"] == "error" and d["code"].startswith("BONE-CONTRACT-")
            and d["code"] != "BONE-CONTRACT-007" and not d["message"].startswith(LATER_CONTRACT_006)]


def compare_contracts(label, kind, units, bone, c):
    """Compares the Bone contract checks with the C ones on units whose
    effects check: the same errors in order. The failures and the counts."""
    failures = []
    counts = collections.Counter()
    for unit in units:
        errors = c[unit]["contracts"]
        if errors is None:
            continue
        found = bone_contracts(bone.get(unit, {}))
        counts["contracts checked"] += 1
        counts["contracts rejected"] += bool(errors)
        if found != errors:
            failures.append(f"{label} {unit}: contracts\n  C: {errors!r:.3000}\n  Bone: {found!r:.3000}")
        elif errors:
            counts["contracts rejected alike"] += 1
        else:
            counts["contracts accepted alike"] += 1
    print(f"{label} {kind}: {counts['contracts checked']} units whose effects check, "
          f"{counts['contracts accepted alike']}/{counts['contracts checked'] - counts['contracts rejected']} "
          f"accepted alike, {counts['contracts rejected alike']}/{counts['contracts rejected']} rejected alike")
    return failures, counts


# What IR lowering (src/ir.c) checks once the contracts check: values dropped
# in statement position, ownership (src/ownership.c), then recursion
# (src/ir_recursion.c), whose BONE-CONTRACT-006 errors have these messages,
# and BONE-CONTRACT-007 when its search reaches the compiler's limit.
RECURSION_006 = LATER_CONTRACT_006


def from_lowering(diagnostic):
    code = diagnostic["code"]
    return (code == "BONE-TYPE-043" or code.startswith("BONE-OWNERSHIP-") or code == "BONE-CONTRACT-007"
            or (code == "BONE-CONTRACT-006" and diagnostic["message"].startswith(RECURSION_006)))


def ownership_in_c(output):
    """The errors IR lowering reports for a unit, from the output of `bone
    check --diagnostic-format=json`: None when an earlier phase rejects it,
    else the dropped values, ownership and recursion errors in order."""
    data = json.loads(output.decode().splitlines()[0])
    if isinstance(data, dict):
        return None
    errors = [d for d in data if d["severity"] == "error"]
    if not all(from_lowering(d) for d in errors):
        return None
    return [resolver.describe(d) for d in errors]


def compare_ownership(label, kind, units, bone, c):
    """Compares the dropped values, ownership and recursion errors of the
    Bone front end with the C compiler's on units whose contracts check:
    the same errors in order."""
    failures = []
    counts = collections.Counter()
    for unit in units:
        errors = c[unit].get("ownership")
        if errors is None:
            continue
        found = bone.get(unit, {}).get("ownership")
        counts["checked"] += 1
        counts["rejected"] += bool(errors)
        if found != errors:
            failures.append(f"{label} {unit}: ownership\n  C: {errors!r:.3000}\n  Bone: {found!r:.3000}")
        elif errors:
            counts["rejected alike"] += 1
            counts["recursion alike"] += any("BONE-CONTRACT-006" in error or "BONE-CONTRACT-007" in error
                                            for error in errors)
        else:
            counts["accepted alike"] += 1
    print(f"{label} {kind}: {counts['checked']} units whose contracts check, "
          f"{counts['accepted alike']}/{counts['checked'] - counts['rejected']} accepted alike, "
          f"{counts['rejected alike']}/{counts['rejected']} rejected alike "
          f"({counts['recursion alike']} for recursion)")
    return failures, counts
