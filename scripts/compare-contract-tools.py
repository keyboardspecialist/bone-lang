#!/usr/bin/env python3
"""Compares the contract tools of two `bone` binaries.

    scripts/compare-contract-tools.py OLD NEW [--tools show,contracts,...]
        [--jobs N] [--work DIR] [--sample N]

Runs `bone show`, `contracts`, `diff`, `patch`, `merge` and `merge-file` of
OLD and NEW on the same inputs and reports every run where they differ in
exit status, standard output, standard error or the files they write. The
inputs are the packages of the corpus (tests/programs, examples, the CLI
fixtures and compiler/) and altered copies of them, made in a scratch
directory: declarations renamed, removed, reordered and edited, `@stable`
tokens added and moved, and the boundary lines of manifests changed. It was
written for stage 5 of docs/design/retire-c-front-end.md, to hold the
contract tools ported to Bone to the C ones they replace.
"""

import argparse
import concurrent.futures
import filecmp
import os
import random
import re
import shutil
import subprocess
import sys
import tempfile

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def units(sample):
    """The packages and files of the corpus, as paths below the repository."""
    found = []
    programs = os.path.join(REPO, "tests", "programs")
    for name in sorted(os.listdir(programs)):
        path = os.path.join(programs, name)
        if os.path.isdir(path):
            found.append(path)
    for name in sorted(os.listdir(os.path.join(REPO, "examples"))):
        found.append(os.path.join(REPO, "examples", name))
    for fixture in ["contracts_cli", "diff_cli", "patch_cli", "merge_cli"]:
        root = os.path.join(REPO, "tests", fixture)
        for directory, subdirectories, files in os.walk(root):
            if any(name.endswith(".bone") for name in files):
                found.append(directory)
                for name in files:
                    if name.endswith(".bone"):
                        found.append(os.path.join(directory, name))
                subdirectories[:] = []
    for name in ["valid.bone", "mutable.bone", "invalid.bone", "unresolved.bone"]:
        found.append(os.path.join(REPO, "tests", name))
    found.append(os.path.join(REPO, "compiler"))
    found.append(os.path.join(REPO, "src", "prelude.bone"))
    if sample:
        random.Random(0).shuffle(found)
        found = found[:sample] + [os.path.join(REPO, "compiler")]
    return found


def run(binary, arguments, cwd, stdin=None):
    completed = subprocess.run([binary] + arguments, cwd=cwd, input=stdin,
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=600)
    return completed.returncode, completed.stdout, completed.stderr


def tree(path):
    """Every file below path with its bytes, or the file's bytes."""
    if os.path.isfile(path):
        with open(path, "rb") as handle:
            return {"": handle.read()}
    contents = {}
    if not os.path.isdir(path):
        return contents
    for directory, _, files in os.walk(path):
        for name in files:
            full = os.path.join(directory, name)
            with open(full, "rb") as handle:
                contents[os.path.relpath(full, path)] = handle.read()
    return contents


class Case:
    """A run of both binaries: arguments, with {old}/{new} standing for a
    copy of each input the run may write, and the inputs to copy."""

    def __init__(self, label, arguments, copies=(), stdin=None, written=()):
        self.label = label
        self.arguments = arguments
        self.copies = list(copies)
        self.stdin = stdin
        self.written = list(written)


def run_case(case, old, new, work):
    outcomes = []
    for side, binary in (("old", old), ("new", new)):
        scratch = tempfile.mkdtemp(dir=work)
        names = {}
        for index, source in enumerate(case.copies):
            target = os.path.join(scratch, "copy%d" % index, os.path.basename(source.rstrip("/")))
            os.makedirs(os.path.dirname(target))
            if os.path.isdir(source):
                shutil.copytree(source, target, symlinks=True)
            else:
                shutil.copy2(source, target)
            names["copy%d" % index] = target
        arguments = [argument.format(scratch=scratch, **names) for argument in case.arguments]
        status, stdout, stderr = run(binary, arguments, scratch, case.stdin)
        stdout = stdout.replace(scratch.encode(), b"<scratch>")
        stderr = stderr.replace(scratch.encode(), b"<scratch>")
        written = {}
        for pattern in case.written:
            written[pattern] = tree(pattern.format(scratch=scratch, **names))
        outcomes.append((status, stdout, stderr, written))
        shutil.rmtree(scratch, ignore_errors=True)
    if outcomes[0] == outcomes[1]:
        return None
    parts = []
    for name, index in (("status", 0), ("stdout", 1), ("stderr", 2), ("files", 3)):
        if outcomes[0][index] != outcomes[1][index]:
            parts.append(name)
    detail = ""
    if outcomes[0][1] != outcomes[1][1]:
        detail += "\n  old stdout: %r\n  new stdout: %r" % (outcomes[0][1][:400], outcomes[1][1][:400])
    if outcomes[0][2] != outcomes[1][2]:
        detail += "\n  old stderr: %r\n  new stderr: %r" % (outcomes[0][2][:400], outcomes[1][2][:400])
    if outcomes[0][0] != outcomes[1][0]:
        detail += "\n  status: %d / %d" % (outcomes[0][0], outcomes[1][0])
    return "%s: %s differ%s" % (case.label, ", ".join(parts), detail)


HEADER = re.compile(rb"^// (\w+) (\S+::.*?)  (sem:1:[0-9a-f]{32}|sem:unavailable)  base fp:([0-9a-f]{16})$",
    re.MULTILINE)


def targets_of(old, unit):
    """The targets of every declaration of a unit, by `bone contracts --all --targets`."""
    status, stdout, _ = run(old, ["contracts", "--all", "--targets", unit], REPO)
    if status != 0:
        return []
    return [(kind.decode(), path.decode(), identity.decode(), fingerprint.decode())
        for kind, path, identity, fingerprint in HEADER.findall(stdout)]


def show_cases(old, unit_list, limit):
    cases = []
    for unit in unit_list:
        found = targets_of(old, unit)
        if os.path.basename(unit) == "compiler":
            found = found[::max(1, len(found) // limit)]
        name = os.path.relpath(unit, REPO)
        if not found:
            cases.append(Case("show %s" % name, ["show", unit, "nothing::here"]))
        for kind, path, identity, _ in found:
            cases.append(Case("show %s %s" % (name, path), ["show", unit, path]))
            cases.append(Case("show %s %s %s" % (name, kind, path), ["show", unit, kind + " " + path]))
            cases.append(Case("show %s %s" % (name, identity), ["show", unit, identity]))
            module, _, declared = path.partition("::")
            cases.append(Case("show %s %s (no module)" % (name, declared), ["show", unit, declared]))
            cases.append(Case("show %s %s::nothing" % (name, module), ["show", unit, module + "::nothing"]))
    return cases


# ---- merge and merge-file ------------------------------------------------------

MERGE_START = re.compile(r"^(?:(?:public|private)\s+)?(?:function|record|enum|type|capability|trait|"
    r"implementation|test|intrinsic)\b|^@|^///")
MERGE_NAME = re.compile(r"\b(?:function|record|enum|type|capability|trait)\s+(\w+)")
MERGE_VARIANTS = []


def merge_split(text):
    """A file's text as its header (module and `use` lines) and its
    top-level declarations, each with the lines after it up to the next."""
    lines = text.splitlines(True)
    header = []
    chunks = []
    for line in lines:
        open_prefix = chunks and (chunks[-1][-1].startswith("@") or chunks[-1][-1].startswith("///"))
        if MERGE_START.match(line) and not open_prefix:
            chunks.append([line])
        elif chunks:
            chunks[-1].append(line)
        else:
            header.append(line)
    return "".join(header), ["".join(chunk) for chunk in chunks]


def merge_join(header, chunks):
    text = header + "".join(chunks)
    return text if text.endswith("\n") else text + "\n"


def merge_name(chunk):
    found = MERGE_NAME.search(chunk)
    return found.group(1) if found else None


def merge_edit(chunk, note):
    """chunk with its declaration's text changed: a doc line above it."""
    return "/// %s\n" % note + chunk


def merge_body_edit(chunk, note):
    """chunk with a comment added in its body, or a doc line when it has none."""
    index = chunk.find("{\n")
    if index < 0 or not merge_name(chunk):
        return merge_edit(chunk, note)
    return chunk[:index + 2] + "    // %s\n" % note + chunk[index + 2:]


def merge_added(name, value):
    return "\npublic function %s() -> Int64 effects { pure } {\n    return %d\n}\n" % (name, value)


def merge_files(unit):
    """The .bone files of a unit by path below it (`` for a lone file), and
    its manifest, or None."""
    if os.path.isfile(unit):
        with open(unit, encoding="utf-8", errors="surrogateescape") as handle:
            return {"": handle.read()}, None
    files = {}
    for directory, subdirectories, names in os.walk(unit):
        if directory != unit and os.path.exists(os.path.join(directory, "bone.package")):
            subdirectories[:] = []
            continue
        for name in names:
            if name.endswith(".bone"):
                full = os.path.join(directory, name)
                with open(full, encoding="utf-8", errors="surrogateescape") as handle:
                    files[os.path.relpath(full, unit)] = handle.read()
    manifest = None
    if os.path.exists(os.path.join(unit, "bone.package")):
        with open(os.path.join(unit, "bone.package"), encoding="utf-8") as handle:
            manifest = handle.read()
        # The copies are made elsewhere: a dependency is named by its
        # absolute path.
        manifest = re.sub(r'^(\s*dependency\s+\w+\s*=\s*")([^"/][^"]*)"',
            lambda found: found.group(1) + os.path.normpath(os.path.join(unit, found.group(2))) + '"',
            manifest, flags=re.MULTILINE)
    return files, manifest


def merge_scenarios(files, manifest):
    """Three-way scenarios on a unit: (name, base, ours, theirs), each side a
    dict of files by path, with `bone.package` for a manifest."""
    if not files:
        return []
    split = {path: merge_split(text) for path, text in files.items()}
    paths = sorted(split)
    main = max(paths, key=lambda path: (len(split[path][1]), path == paths[0]))
    header, chunks = split[main]
    modules = re.findall(r"^module\s+([\w.]+)", header, re.MULTILINE)
    module = modules[0] if modules else "merge"
    base = dict(files)
    if manifest is not None:
        base["bone.package"] = manifest
    scenarios = []

    def side(changes):
        result = dict(base)
        for path, text in changes.items():
            if text is None:
                result.pop(path, None)
            else:
                result[path] = text
        return result

    def with_chunks(new_chunks, new_header=None):
        return {main: merge_join(header if new_header is None else new_header, new_chunks)}

    def changed(index, note, body=False):
        edited = list(chunks)
        edited[index] = (merge_body_edit if body else merge_edit)(edited[index], note)
        return edited

    count = len(chunks)
    if count:
        first, last = 0, count - 1
        scenarios.append(("one side edits", base, side(with_chunks(changed(first, "ours"))), base))
        scenarios.append(("theirs edits", base, base, side(with_chunks(changed(last, "theirs", True)))))
        scenarios.append(("each edits another", base, side(with_chunks(changed(first, "ours"))),
            side(with_chunks(changed(last, "theirs", True)))))
        scenarios.append(("both edit identically", base, side(with_chunks(changed(first, "both"))),
            side(with_chunks(changed(first, "both")))))
        scenarios.append(("both edit differently", base, side(with_chunks(changed(first, "ours"))),
            side(with_chunks(changed(first, "theirs", True)))))
        removed = chunks[:last] + chunks[last + 1:]
        scenarios.append(("ours removes, theirs edits", base, side(with_chunks(removed)),
            side(with_chunks(changed(last, "theirs")))))
        scenarios.append(("theirs removes", base, side(with_chunks(changed(first, "ours"))),
            side(with_chunks(removed))))
    scenarios.append(("both add the same", base, side(with_chunks(chunks + [merge_added("merge_added", 1)])),
        side(with_chunks(chunks + [merge_added("merge_added", 1)]))))
    scenarios.append(("both add differently", base, side(with_chunks(chunks + [merge_added("merge_added", 1)])),
        side(with_chunks(chunks + [merge_added("merge_added", 2)]))))
    scenarios.append(("each adds its own", base,
        side(with_chunks([merge_added("merge_ours", 1)] + chunks)),
        side(with_chunks(chunks[:1] + [merge_added("merge_theirs", 2)] + chunks[1:]))))
    # `use` lines: ours drops the first, theirs adds one of another file's
    # public declarations, or groups two of the same module.
    uses = re.findall(r"^use [^\n]*\n", header, re.MULTILINE)
    others = []
    for path in paths:
        if path == main:
            continue
        other_header, other_chunks = split[path]
        other_module = re.findall(r"^module\s+([\w.]+)", other_header, re.MULTILINE)
        for chunk in other_chunks:
            name = merge_name(chunk)
            if other_module and name and re.search(r"^public\s", chunk, re.MULTILINE) \
                    and other_module[0] != module:
                others.append("use %s.%s\n" % (other_module[0], name))
    ours_header = header.replace(uses[0], "", 1) if uses else header
    theirs_header = header
    if others:
        line = others[0]
        if uses:
            theirs_header = header.replace(uses[-1], uses[-1] + line, 1)
        else:
            theirs_header = header.rstrip("\n") + "\n\n" + line + "\n"
    if uses or others:
        scenarios.append(("use lines", base, side(with_chunks(chunks, ours_header)),
            side(with_chunks(chunks, theirs_header))))
    grouped = None
    by_module = {}
    for line in uses:
        found = re.match(r"use ([\w.]+)\.(\w+)\n", line)
        if found:
            by_module.setdefault(found.group(1), []).append((line, found.group(2)))
    for module_name, names in by_module.items():
        if len(names) >= 2:
            rewritten = header.replace(names[0][0], "use %s.{%s, %s}\n" % (module_name, names[0][1], names[1][1]), 1)
            grouped = rewritten.replace(names[1][0], "", 1)
            break
    if grouped is not None:
        scenarios.append(("grouped use lines", base, side(with_chunks(chunks, grouped)),
            side(with_chunks(chunks, ours_header))))
    # Declarations moved between files.
    if count >= 2:
        moved = chunks[-1]
        target = None
        for path in paths:
            if path != main and re.findall(r"^module\s+([\w.]+)", split[path][0], re.MULTILINE) == [module]:
                target = path
        theirs_files = with_chunks(chunks[:-1])
        if target is None:
            target = os.path.join(os.path.dirname(main), "merge_moved.bone") if main else None
            if target is not None:
                theirs_files[target] = merge_join(header, [moved])
        else:
            theirs_files[target] = merge_join(split[target][0], split[target][1] + ["\n" + moved])
        if target is not None:
            scenarios.append(("theirs moves", base, side(with_chunks(changed(count - 1, "ours"))), side(theirs_files)))
            scenarios.append(("theirs moves, ours removes the file", base,
                side(dict({path: None for path in paths if path != main}, **with_chunks(chunks))), side(theirs_files)))
    # Comments outside declarations.
    commented = list(chunks)
    if commented:
        commented[0] = "// a comment above, from theirs\n" + commented[0]
    scenarios.append(("comments", base, side(with_chunks(chunks, "// header comment from ours\n" + header)),
        side(with_chunks(commented))))
    # @stable renames.
    functions = [index for index, chunk in enumerate(chunks) if re.search(r"^(public\s+)?function\s", chunk, re.MULTILINE)
        and "@stable" not in chunk and "@entry" not in chunk]
    if functions:
        index = functions[0]
        name = merge_name(chunks[index])
        stable = list(chunks)
        stable[index] = '@stable("merge.token")\n' + stable[index]
        stable_base = dict(base)
        stable_base.update(with_chunks(stable))
        renamed = list(stable)
        renamed[index] = re.sub(r"\bfunction\s+%s\b" % name, "function %s_renamed" % name, renamed[index], 1)
        edited = list(stable)
        edited[index] = merge_body_edit(edited[index], "theirs")
        ours_side = dict(stable_base)
        ours_side.update(with_chunks(renamed))
        theirs_side = dict(stable_base)
        theirs_side.update(with_chunks(edited))
        scenarios.append(("stable rename and edit", stable_base, ours_side, theirs_side))
        scenarios.append(("stable rename on both", stable_base, ours_side, ours_side))
    # Boundary lines.
    if main != "" or len(paths) > 1:
        line_deny = "deny Console in %s\n" % module
        line_confine = "confine Console to %s\n" % module
        manifest_text = manifest or ""

        def with_manifest(extra):
            result = dict(base)
            result["bone.package"] = manifest_text + extra
            return result

        scenarios.append(("boundary on theirs", base, base, with_manifest(line_deny)))
        scenarios.append(("boundary on ours", base, with_manifest(line_deny), base))
        scenarios.append(("boundary on both, same", base, with_manifest(line_deny), with_manifest(line_deny)))
        scenarios.append(("boundary on both, different", base, with_manifest(line_deny),
            with_manifest(line_confine)))
        if manifest is not None and re.search(r"^(confine|deny)\s", manifest, re.MULTILINE):
            stripped = re.sub(r"^(confine|deny)\s[^\n]*\n?", "", manifest, count=1, flags=re.MULTILINE)
            narrowed = dict(base)
            narrowed["bone.package"] = stripped
            scenarios.append(("boundary removed by theirs", base, base, narrowed))
    return scenarios


def merge_write(root, contents, lone):
    os.makedirs(root, exist_ok=True)
    for path, text in contents.items():
        target = os.path.join(root, lone if path == "" else path)
        os.makedirs(os.path.dirname(target), exist_ok=True)
        with open(target, "w", encoding="utf-8", errors="surrogateescape") as handle:
            handle.write(text)


def merge_variants(unit_list, limit):
    """Writes the scenarios of each unit below a scratch directory: for each,
    (label, base, ours, theirs, lone), the three sides' paths and whether
    they are lone files."""
    root = tempfile.mkdtemp(prefix="bone-merge-variants-")
    MERGE_VARIANTS.append(root)
    made = []
    extra = [os.path.join(REPO, "tests", "packages", name) for name in ("boundaries/patched", "valid")]
    for number, unit in enumerate(unit_list + extra):
        files, manifest = merge_files(unit)
        scenarios = merge_scenarios(files, manifest)
        if os.path.basename(unit) == "compiler":
            scenarios = [scenario for scenario in scenarios
                if scenario[0] in ("each edits another", "both edit differently", "theirs moves")]
        lone = os.path.isfile(unit)
        name = os.path.relpath(unit, REPO)
        for index, (label, base, ours, theirs) in enumerate(scenarios):
            directory = os.path.join(root, "%d-%d" % (number, index))
            sides = []
            for side_name, contents in (("base", base), ("ours", ours), ("theirs", theirs)):
                side_root = os.path.join(directory, side_name)
                merge_write(side_root, contents, os.path.basename(unit))
                sides.append(os.path.join(side_root, os.path.basename(unit)) if lone else side_root)
            made.append(("%s: %s" % (name, label), sides[0], sides[1], sides[2], lone, unit))
    empty = os.path.join(root, "empty")
    os.makedirs(empty)
    return made, empty


def merge_cases(old, unit_list, limit):
    variants, empty = merge_variants(unit_list, limit)
    cases = []
    for number, (label, base, ours, theirs, lone, unit) in enumerate(variants):
        heavy = os.path.basename(unit) == "compiler"
        copies = [base, ours, theirs, empty]
        cases.append(Case("merge %s (new directory)" % label,
            ["merge", "{copy0}", "{copy1}", "{copy2}", "-o", "{scratch}/out"], copies, written=["{scratch}"]))
        if not lone:
            cases.append(Case("merge %s (ours' directory)" % label,
                ["merge", "{copy0}", "{copy1}", "{copy2}", "-o", "{copy1}"], copies, written=["{scratch}"]))
        if heavy or number % 4 != 0:
            continue
        cases.append(Case("merge %s (empty directory)" % label,
            ["merge", "{copy0}", "{copy1}", "{copy2}", "-o", "{copy3}"], copies, written=["{scratch}"]))
        cases.append(Case("merge %s (dry run)" % label,
            ["merge", "--dry-run", "{copy0}", "{copy1}", "{copy2}"], copies, written=["{scratch}"]))
        cases.append(Case("merge %s (dry run, -o)" % label,
            ["merge", "--dry-run", "{copy0}", "{copy1}", "{copy2}", "-o", "{scratch}/out"], copies,
            written=["{scratch}"]))
    # Error paths, on a few units.
    small = [variant for variant in variants if os.path.basename(variant[5]) != "compiler"][:40]
    for label, base, ours, theirs, lone, unit in small[:10]:
        copies = [base, ours, theirs, empty]
        cases.append(Case("merge %s (missing base)" % label,
            ["merge", "{scratch}/missing", "{copy1}", "{copy2}", "-o", "{scratch}/out"], copies, written=["{scratch}"]))
        cases.append(Case("merge %s (output not empty)" % label,
            ["merge", "{copy0}", "{copy1}", "{copy2}", "-o", "{copy0}"], copies, written=["{scratch}"]))
        cases.append(Case("merge %s (output a file)" % label,
            ["merge", "{copy0}", "{copy1}", "{copy2}", "-o", "{copy1}" + ("" if lone else "/x")], copies,
            written=["{scratch}"]))
        cases.append(Case("merge %s (two operands)" % label,
            ["merge", "{copy0}", "{copy1}", "-o", "{scratch}/out"], copies, written=["{scratch}"]))
        cases.append(Case("merge %s (no output)" % label,
            ["merge", "{copy0}", "{copy1}", "{copy2}"], copies, written=["{scratch}"]))
        cases.append(Case("merge %s (option)" % label,
            ["merge", "--no-such", "{copy0}", "{copy1}", "{copy2}", "-o", "{scratch}/out"], copies))
    for unit in unit_list:
        if os.path.isfile(unit) and unit.endswith(".bone") and os.path.basename(unit) in ("invalid.bone", "unresolved.bone"):
            valid = os.path.join(REPO, "tests", "valid.bone")
            cases.append(Case("merge %s does not check" % os.path.relpath(unit, REPO),
                ["merge", "{copy0}", "{copy1}", "{copy2}", "-o", "{scratch}/out"], [unit, valid, unit],
                written=["{scratch}"]))
            cases.append(Case("merge mixed kinds with %s" % os.path.relpath(unit, REPO),
                ["merge", "{copy0}", "{copy1}", "{copy2}", "-o", "{scratch}/out"],
                [unit, os.path.join(REPO, "examples", "json"), unit], written=["{scratch}"]))
    return cases


def merge_file_cases(old, unit_list, limit):
    variants, _ = merge_variants(unit_list, limit)
    cases = []
    broken = os.path.join(MERGE_VARIANTS[-1], "broken.bone")
    with open(broken, "w") as handle:
        handle.write("module shop.catalog\n\npublic function (\n")
    nul = os.path.join(MERGE_VARIANTS[-1], "nul.bone")
    with open(nul, "wb") as handle:
        handle.write(b"module a\x00\n")
    invalid = os.path.join(MERGE_VARIANTS[-1], "invalid.bone")
    with open(invalid, "wb") as handle:
        handle.write(b"module a\n\xff\n")
    empty = os.path.join(MERGE_VARIANTS[-1], "empty.bone")
    open(empty, "w").close()
    seen = 0
    for label, base, ours, theirs, lone, unit in variants:
        if lone:
            pairs = [("", base, ours, theirs)]
        else:
            pairs = []
            for directory, _, names in os.walk(ours):
                for name in names:
                    if not name.endswith(".bone"):
                        continue
                    relative = os.path.relpath(os.path.join(directory, name), ours)
                    if os.path.exists(os.path.join(base, relative)) and os.path.exists(os.path.join(theirs, relative)):
                        pairs.append((relative, os.path.join(base, relative), os.path.join(ours, relative),
                            os.path.join(theirs, relative)))
        for relative, base_file, ours_file, theirs_file in sorted(pairs):
            if os.path.basename(unit) == "compiler" and filecmp.cmp(base_file, ours_file, shallow=False) \
                    and filecmp.cmp(base_file, theirs_file, shallow=False):
                continue
            cases.append(Case("merge-file %s %s" % (label, relative),
                ["merge-file", "{copy0}", "{copy1}", "{copy2}", relative or "file.bone"],
                [base_file, ours_file, theirs_file], written=["{scratch}"]))
            seen += 1
            if seen % 7 == 0:
                cases.append(Case("merge-file %s %s (no label)" % (label, relative),
                    ["merge-file", "{copy0}", "{copy1}", "{copy2}"], [base_file, ours_file, theirs_file],
                    written=["{scratch}"]))
            if seen % 25 == 0:
                for bad_name, bad in (("broken", broken), ("nul", nul), ("invalid", invalid), ("empty", empty)):
                    cases.append(Case("merge-file %s %s (%s theirs)" % (label, relative, bad_name),
                        ["merge-file", "{copy0}", "{copy1}", "{copy2}", "x.bone"], [base_file, ours_file, bad],
                        written=["{scratch}"]))
                    cases.append(Case("merge-file %s %s (%s base)" % (label, relative, bad_name),
                        ["merge-file", "{copy2}", "{copy1}", "{copy0}", "x.bone"], [base_file, ours_file, bad],
                        written=["{scratch}"]))
                cases.append(Case("merge-file %s %s (missing)" % (label, relative),
                    ["merge-file", "{copy0}", "{copy1}", "{scratch}/missing.bone"], [base_file, ours_file],
                    written=["{scratch}"]))
                cases.append(Case("merge-file %s %s (directory)" % (label, relative),
                    ["merge-file", "{copy0}", "{copy1}", "{scratch}"], [base_file, ours_file],
                    written=["{scratch}"]))
                cases.append(Case("merge-file %s %s (usage)" % (label, relative),
                    ["merge-file", "{copy0}", "{copy1}"], [base_file, ours_file], written=["{scratch}"]))
    return cases


TOOLS = {
    "show": show_cases,
    "merge": merge_cases,
    "merge-file": merge_file_cases,
}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("old")
    parser.add_argument("new")
    parser.add_argument("--tools", default=",".join(TOOLS))
    parser.add_argument("--jobs", type=int, default=6)
    parser.add_argument("--work", default=None)
    parser.add_argument("--sample", type=int, default=0,
        help="only this many units of the corpus, and compiler/")
    parser.add_argument("--limit", type=int, default=20,
        help="declarations of compiler/ to try a tool on")
    arguments = parser.parse_args()
    old = os.path.abspath(arguments.old)
    new = os.path.abspath(arguments.new)
    work = arguments.work or tempfile.mkdtemp(prefix="bone-compare-")
    os.makedirs(work, exist_ok=True)
    unit_list = units(arguments.sample)
    cases = []
    for tool in arguments.tools.split(","):
        made = TOOLS[tool](old, unit_list, arguments.limit)
        print("%s: %d runs" % (tool, len(made)), flush=True)
        cases += made
    differences = []
    with concurrent.futures.ThreadPoolExecutor(arguments.jobs) as pool:
        for difference in pool.map(lambda case: run_case(case, old, new, work), cases):
            if difference is not None:
                differences.append(difference)
                print(difference, flush=True)
    print("%d runs, %d differ" % (len(cases), len(differences)))
    shutil.rmtree(work, ignore_errors=True)
    for variants in MERGE_VARIANTS:
        shutil.rmtree(variants, ignore_errors=True)
    return 1 if differences else 0


if __name__ == "__main__":
    sys.exit(main())
