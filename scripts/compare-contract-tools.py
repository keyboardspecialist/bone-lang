#!/usr/bin/env python3
"""Compares the contract tools of two `bone` binaries.

    scripts/compare-contract-tools.py OLD NEW [--tools show,contracts,...]
        [--jobs N] [--work DIR] [--sample N] [--every N] [--list]

Runs `bone show`, `contracts`, `diff`, `patch`, `merge` and `merge-file` of
OLD and NEW on the same inputs and reports every run where they differ in
exit status, standard output, standard error or the files they write. The
inputs are the packages of the corpus (tests/programs, examples, the CLI
fixtures and compiler/) and altered copies of them, made in a scratch
directory: declarations renamed, removed, reordered and edited, `@stable`
tokens added and moved, and the boundary lines of manifests changed. It was
written for stage 5 of docs/design/retire-c-front-end.md, to hold the
contract tools ported to Bone to the C ones they replace.

With --every N it runs a deterministic sample: the cases are grouped by
kind (the label without the unit, file and declaration it names), and of
each kind the first and every Nth after it run, so every kind the
generator makes is kept. --list prints the chosen cases and runs nothing.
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


PATCHES = []


def patch_file(text):
    """Writes a patch into a directory kept until the sweep ends; its path."""
    if not PATCHES:
        PATCHES.append(tempfile.mkdtemp(prefix="bone-patches-"))
    path = os.path.join(PATCHES[0], "p%05d.patch" % len(os.listdir(PATCHES[0])))
    with open(path, "wb") as handle:
        handle.write(text if isinstance(text, bytes) else text.encode())
    return path


def root_files(unit):
    """The .bone files of a unit with their module paths, relative to it."""
    if os.path.isfile(unit):
        paths = [(unit, os.path.basename(unit))]
    else:
        paths = []
        for directory, _, files in os.walk(unit):
            for name in sorted(files):
                if name.endswith(".bone"):
                    full = os.path.join(directory, name)
                    paths.append((full, os.path.relpath(full, unit)))
    found = []
    for full, relative in sorted(paths, key=lambda pair: pair[1]):
        with open(full, "rb") as handle:
            match = re.search(rb"^\s*module\s+([\w.]+)", handle.read(), re.MULTILINE)
        if match:
            found.append((relative, match.group(1).decode()))
    return found


def shown_text(old, unit, kind, path):
    """A declaration's text as `bone show` prints it, without its target line."""
    status, stdout, _ = run(old, ["show", unit, kind + " " + path], REPO)
    if status != 0:
        return None
    return stdout.split(b"\n", 1)[1].decode("utf-8", "replace")


MALFORMED = [
    "",
    "bone-patch 2\n",
    "bone-patch 1\n",
    "bone-patch 1\n\n\n",
    "bone-patch 1\nremove a::b\nbase fp:0123456789abcdef\x00\n",
    "bone-patch 1\nrename a::b\n",
    "bone-patch 1\nremove a::b\nbase fp:0123456789abcdef\n<<<\nx\n>>>\n",
    "bone-patch 1\nadd a\nbase fp:0123456789abcdef\n<<<\nx\n>>>\n",
    "bone-patch 1\nremove a::b\nbase fp:0123456789abcdef\nbase fp:0123456789abcdef\n",
    "bone-patch 1\nremove a::b\nbase fp:0123\n",
    "bone-patch 1\nremove a::b\nbase 0123456789abcdef\n",
    "bone-patch 1\nreplace a::b\nbase fp:0123456789ABCDEG\n<<<\nx\n>>>\n",
    "bone-patch 1\nreplace a::b\nin a.bone\n",
    "bone-patch 1\nadd a\nin a.bone\nin b.bone\n<<<\nx\n>>>\n",
    "bone-patch 1\nremove a::b\nafter a::c\n",
    "bone-patch 1\nadd a\nafter a::c\nafter a::d\n<<<\nx\n>>>\n",
    "bone-patch 1\nadd a\nwhere a.bone\n",
    "bone-patch 1\nreplace a::b\nhow\n",
    "bone-patch 1\nremove a::b\nhow\n",
    "bone-patch 1\nremove a::b\n",
    "bone-patch 1\nreplace a::b\nbase fp:0123456789abcdef\n",
    "bone-patch 1\nadd a\n\n<<<\nx\n>>>\n",
    "bone-patch 1\nadd a\n<<<\nx\n",
    "bone-patch 1\nadd a\n<<<\n  \n\t\n>>>\n",
    "bone-patch 1\nadd a\n<<<\n// function a::b  sem:1:00  base fp:0123456789abcdef\n\n>>>\n",
    "bone-patch 1\r\nadd a\r\n<<<\r\nx\r\n>>> \r\n",
    "  bone-patch 1\nremove a::b\nbase fp:0123456789abcdef\n",
    "bone-patch 1  \t\nremove a::b\nbase fp:0123456789abcdef\n>>>\n",
    "bone-patch 1\nremove a::b\nbase fp:0123456789abcdef\nremove\n",
    "bone-patch 1\nreplace\ta::b\nbase\tfp:0123456789abcdef\n<<<\n>>>\n",
    b"bone-patch 1\nremove \xff::b\nbase fp:0123456789abcdef\n",
]


def patch_cases(old, unit_list, limit):
    """Patches for every unit, written from its targets: declarations
    replaced with edited copies, removed and added, stale fingerprints,
    unknown and ambiguous targets, operations that conflict, patches that
    leave the package not checking, malformed patches, a patch on standard
    input, `--dry-run`, and usage errors."""
    cases = []
    small = None

    def case(label, unit, text, options=(), stdin=False):
        if stdin:
            data = text if isinstance(text, bytes) else text.encode()
            cases.append(Case(label, ["patch"] + list(options) + ["{copy0}", "-"], copies=[unit],
                stdin=data, written=["{copy0}"]))
        else:
            cases.append(Case(label, ["patch"] + list(options) + ["{copy0}", patch_file(text)],
                copies=[unit], written=["{copy0}"]))

    for unit in unit_list:
        name = os.path.relpath(unit, REPO)
        found = targets_of(old, unit)
        compiler = os.path.basename(unit) == "compiler"
        if not found:
            case("patch %s (no targets)" % name, unit,
                "bone-patch 1\nremove nothing::here\nbase fp:0123456789abcdef\n")
            continue
        if small is None and not compiler and os.path.isdir(unit) and len(found) >= 3:
            small = unit
        files = root_files(unit)
        step = max(1, len(found) // (2 if compiler else 3))
        chosen = found[::step][:2 if compiler else 3]
        texts = {}
        for kind, path, _, _ in chosen:
            texts[path] = shown_text(old, unit, kind, path)
        first_kind, first_path, first_id, first_fp = chosen[0]
        first_text = texts[first_path]
        module = first_path.partition("::")[0]
        if first_text is None:
            continue
        edited = "/// Edited by the sweep.\n" + first_text
        case("patch %s replace %s" % (name, first_path), unit,
            "bone-patch 1\n\nreplace %s %s\nbase fp:%s\n<<<\n%s>>>\n" % (first_kind, first_path, first_fp, edited))
        if compiler:
            anchor = found[len(found) // 2]
            anchor_module = anchor[1].partition("::")[0]
            case("patch %s add after %s" % (name, anchor[1]), unit,
                "bone-patch 1\nadd %s\nafter %s\n<<<\nfunction sweep_added() -> Int64 effects { pure } { return 1 }\n>>>\n"
                % (anchor_module, anchor[2]))
            continue
        # The target line kept, CRLF line ends, blank lines around the text.
        for index, (kind, path, identity, fingerprint) in enumerate(chosen[1:]):
            text = texts[path]
            if text is None:
                continue
            if index == 0:
                body = "// %s %s  %s  base fp:%s\n%s" % (kind, path, identity, fingerprint, re.sub(r"\b1\b", "2", text, 1))
                patch = "bone-patch 1\nreplace %s\nbase fp:%s\n<<<\n%s>>>\n" % (identity, fingerprint, body)
            else:
                body = "\n\n  " + text.replace("\n", "  \n")
                patch = ("bone-patch 1\nreplace %s\nbase fp:%s\n<<<\n%s>>>\n" % (path, fingerprint, body)).replace("\n", "\r\n")
            case("patch %s replace %s (%d)" % (name, path, index), unit, patch)
        # Through standard input, with the options that are ignored.
        case("patch %s replace %s (stdin)" % (name, first_path), unit,
            "bone-patch 1\nreplace %s\nbase fp:%s\n<<<\n%s>>>\n" % (first_path, first_fp, edited),
            options=["--no-behavior", "--seed", "7", "--accept-broken"], stdin=True)
        case("patch %s remove %s" % (name, first_path), unit,
            "bone-patch 1\nremove %s\nbase fp:%s\n" % (first_path, first_fp))
        last = chosen[-1]
        case("patch %s remove %s (dry run)" % (name, last[1]), unit,
            "bone-patch 1\nremove %s\nbase fp:%s\n" % (last[1], last[3]), options=["--dry-run"])
        stale = ("0" if first_fp[0] != "0" else "1") + first_fp[1:]
        case("patch %s stale %s" % (name, first_path), unit,
            "bone-patch 1\nreplace %s\nbase fp:%s\n<<<\n%s>>>\n\nremove %s::nothing\nbase fp:%s\n\nremove nothing\nbase fp:%s\n\nremove stable:nothing\nbase fp:%s\n"
            % (first_path, stale.upper(), edited, module, first_fp, first_fp, first_fp))
        paths = [path for _, path, _, _ in found]
        for path in sorted(set(path for path in paths if paths.count(path) > 1))[:1]:
            case("patch %s ambiguous %s" % (name, path), unit,
                "bone-patch 1\nremove %s\nbase fp:%s\n" % (path, first_fp))
        # Identity changes, two declarations, text that does not parse.
        declared = first_path.partition("::")[2]
        renamed = re.sub(r"\b%s\b" % re.escape(declared), declared + "_renamed", first_text, 1) \
            if re.match(r"^\w+$", declared) else first_text
        case("patch %s rename %s" % (name, first_path), unit,
            "bone-patch 1\nreplace %s\nbase fp:%s\n<<<\n@stable(\"sweep.token\")\n%s>>>\n\nreplace %s\nbase fp:%s\n<<<\n%s>>>\n"
            % (first_path, first_fp, first_text, chosen[-1][1], chosen[-1][3], renamed if len(chosen) == 1 else
                re.sub(r"\b%s\b" % re.escape(chosen[-1][1].partition("::")[2]),
                    chosen[-1][1].partition("::")[2] + "_renamed", texts[chosen[-1][1]] or "", 1)))
        case("patch %s replace with two" % name, unit,
            "bone-patch 1\nreplace %s\nbase fp:%s\n<<<\n%s\nfunction sweep_two() -> Int64 effects { pure } { return 2 }\n>>>\n"
            % (first_path, first_fp, first_text))
        case("patch %s replace not parsing" % name, unit,
            "bone-patch 1\nreplace %s\nbase fp:%s\n<<<\nfunction broken( {\n>>>\n" % (first_path, first_fp))
        # Adds: at the end, in a file, after a target, and the errors.
        module_files = [relative for relative, declared_module in files if declared_module == module]
        other = [path for _, path, _, _ in found if path.partition("::")[0] != module]
        addition = "/// Added by the sweep.\nfunction sweep_added() -> Int64 effects { pure } { return 1 }\n"
        case("patch %s add" % name, unit,
            "bone-patch 1\nadd %s\n<<<\n%s\nfunction sweep_other(x: Int64) -> Int64 effects { pure } { return x }\n>>>\n"
            % (module, addition))
        if module_files:
            in_file = module_files[-1]
            case("patch %s add in %s after" % (name, in_file), unit,
                "bone-patch 1\nadd %s\nin ./%s\n<<<\n%s>>>\n\nadd %s\nafter %s\n<<<\n\n  %s>>>\n"
                % (module, in_file, addition, module, first_id, addition.replace("sweep_added", "sweep_after")))
            case("patch %s add in full path" % name, unit,
                "bone-patch 1\nadd %s\nin %s\nafter %s\n<<<\n%s>>>\n"
                % (module, in_file, chosen[-1][1], addition))
        case("patch %s add errors" % name, unit,
            "bone-patch 1\nadd %s\nin nope.bone\n<<<\n%s>>>\n\nadd no.such.module\n<<<\n%s>>>\n\nadd %s\nafter %s\n<<<\n%s>>>\n\nadd %s\nafter %s::nothing\n<<<\n%s>>>\n"
            % (module, addition, addition, module, other[0] if other else module + "::nothing", addition,
                module, module, addition))
        case("patch %s add duplicate" % name, unit,
            "bone-patch 1\nadd %s\n<<<\n%s>>>\n" % (module, first_text))
        # Operations that conflict, and several at once. Removing the last
        # two declarations of a file overlaps: each takes the blank line
        # between them.
        if len(found) >= 2:
            case("patch %s remove the last two" % name, unit,
                "bone-patch 1\nremove %s\nbase fp:%s\nremove %s\nbase fp:%s\n"
                % (found[-2][2], found[-2][3], found[-1][2], found[-1][3]))
        case("patch %s conflicts" % name, unit,
            "bone-patch 1\nremove %s\nbase fp:%s\nreplace %s\nbase fp:%s\n<<<\n%s>>>\nadd %s\nafter %s\n<<<\n%s>>>\n"
            % (first_path, first_fp, first_id, first_fp, edited, module, first_path, addition))
        if len(chosen) >= 3:
            a, b, c = chosen[0], chosen[1], chosen[2]
            case("patch %s several" % name, unit,
                "bone-patch 1\nreplace %s\nbase fp:%s\n<<<\n%s>>>\nremove %s\nbase fp:%s\nadd %s\nafter %s\n<<<\n%s>>>\n"
                % (a[1], a[3], edited, b[1], b[3], c[1].partition("::")[0], c[1], addition), options=["--dry-run"])
            case("patch %s several (written)" % name, unit,
                "bone-patch 1\nreplace %s\nbase fp:%s\n<<<\n%s>>>\nremove %s\nbase fp:%s\nadd %s\nafter %s\n<<<\n%s>>>\n"
                % (a[1], a[3], edited, b[1], b[3], c[1].partition("::")[0], c[1], addition))
    # Malformed patches, and usage errors, on a small package and a lone file.
    lone = os.path.join(REPO, "tests", "valid.bone")
    for unit in [small, lone]:
        if unit is None:
            continue
        name = os.path.relpath(unit, REPO)
        for index, text in enumerate(MALFORMED):
            case("patch %s malformed %d" % (name, index), unit, text)
        case("patch %s malformed (stdin)" % name, unit, MALFORMED[5], stdin=True)
    some = patch_file("bone-patch 1\nremove a::b\nbase fp:0123456789abcdef\n")
    link = os.path.join(PATCHES[0], "link")
    os.symlink(small or lone, link)
    for label, arguments in [
        ("no operands", ["patch"]),
        ("one operand", ["patch", "{copy0}"]),
        ("three operands", ["patch", "{copy0}", some, some]),
        ("option operand", ["patch", "-x", some]),
        ("unknown option", ["patch", "--fast", "{copy0}", some]),
        ("seed without value", ["patch", "--seed"]),
        ("bad seed", ["patch", "--seed", "x", "{copy0}", some]),
        ("patch option", ["patch", "{copy0}", "-p"]),
        ("missing patch", ["patch", "{copy0}", os.path.join(PATCHES[0], "missing.patch")]),
        ("directory patch", ["patch", "{copy0}", PATCHES[0]]),
        ("missing package", ["patch", "{scratch}/missing", some]),
        ("missing package, malformed", ["patch", "{scratch}/missing", patch_file("x")]),
        ("not a package", ["patch", some, some]),
        ("symbolic link", ["patch", link, some]),
    ]:
        cases.append(Case("patch usage: %s" % label, arguments, copies=[small or lone], written=["{copy0}"]))
    return cases


# `bone diff`: every unit against itself and against altered copies of
# itself, in both directions and with each choice of source lines, pairs of
# different units, and the error paths.

DECLARATION = re.compile(
    r'^(?:public |private )?(function|record|enum|type|capability|trait|implementation|test)\b\s*(\w+|"[^"]*")?')


def split_declarations(text):
    """A file's text before its first declaration, and each declaration with
    the `///` and `@` lines above it and the lines after it."""
    lines = text.splitlines(keepends=True)
    starts = []
    for index, line in enumerate(lines):
        if DECLARATION.match(line):
            start = index
            while start > 0 and (lines[start - 1].startswith("///") or lines[start - 1].startswith("@")):
                start -= 1
            if not starts or start > starts[-1]:
                starts.append(start)
    if not starts:
        return text, []
    head = "".join(lines[:starts[0]])
    chunks = ["".join(lines[start:end]) for start, end in zip(starts, starts[1:] + [len(lines)])]
    return head, chunks


def declared(chunk):
    """The kind and name of a declaration's chunk."""
    for line in chunk.splitlines():
        found = DECLARATION.match(line)
        if found:
            return found.group(1), found.group(2) or ""
    return "", ""


def package_files(unit):
    """The source files of a unit's root package, by path below it ("" for a
    lone file), and its manifest's text or None."""
    if os.path.isfile(unit):
        with open(unit, encoding="utf-8", errors="surrogateescape") as handle:
            return {"": handle.read()}, None
    files = {}
    for directory, subdirectories, names in os.walk(unit):
        if directory != unit and os.path.exists(os.path.join(directory, "bone.package")):
            subdirectories[:] = []
            continue
        subdirectories.sort()
        for name in sorted(names):
            if name.endswith(".bone"):
                full = os.path.join(directory, name)
                with open(full, encoding="utf-8", errors="surrogateescape") as handle:
                    files[os.path.relpath(full, unit)] = handle.read()
    manifest = None
    if os.path.exists(os.path.join(unit, "bone.package")):
        with open(os.path.join(unit, "bone.package"), encoding="utf-8", errors="surrogateescape") as handle:
            manifest = handle.read()
    return files, manifest


class Version:
    """A unit's files and manifest, as altered."""

    def __init__(self, files, manifest):
        self.files = dict(files)
        self.manifest = manifest

    def chunks(self):
        """Every declaration: (file, position in file, chunk)."""
        found = []
        for path in sorted(self.files):
            _, chunks = split_declarations(self.files[path])
            for position, chunk in enumerate(chunks):
                found.append((path, position, chunk))
        return found

    def replaced(self, path, position, chunk):
        head, chunks = split_declarations(self.files[path])
        if chunk is None:
            del chunks[position]
        else:
            chunks[position] = chunk
        copy = Version(self.files, self.manifest)
        copy.files[path] = head + "".join(chunks)
        return copy

    def unique(self, name):
        """Whether name is written once in the unit."""
        if not name:
            return False
        pattern = re.compile(r"\b%s\b" % re.escape(name))
        return sum(len(pattern.findall(text)) for text in self.files.values()) == 1

    def pick(self, kinds=None, unique=False, having=None):
        """The first declaration of one of kinds, named once in the unit
        when unique, whose chunk matches having; or None."""
        for path, position, chunk in self.chunks():
            kind, name = declared(chunk)
            if kinds and kind not in kinds:
                continue
            if unique and not self.unique(name):
                continue
            if having and not re.search(having, chunk, re.MULTILINE):
                continue
            return path, position, chunk
        return None

    def pick_any(self, kinds=None, having=None):
        return self.pick(kinds, True, having) or self.pick(kinds, False, having)


def header_line(chunk):
    lines = chunk.splitlines(keepends=True)
    for index, line in enumerate(lines):
        if DECLARATION.match(line):
            return lines, index
    return lines, 0


def with_header(chunk, change):
    lines, index = header_line(chunk)
    changed = change(lines[index])
    if changed == lines[index]:
        return None
    lines[index] = changed
    return "".join(lines)


def edit_chunk(base, kinds, change, unique=False, having=None):
    """base with the first fitting declaration's chunk changed, or None."""
    picked = base.pick(kinds, True, having) if unique else None
    picked = picked or base.pick(kinds, False, having)
    if picked is None:
        return None
    path, position, chunk = picked
    changed = change(chunk)
    if changed is None or changed == chunk:
        return None
    return base.replaced(path, position, changed)


def stable_line(token):
    return '@stable("%s")\n' % token


def add_stable(chunk, token):
    lines, index = header_line(chunk)
    lines.insert(index, stable_line(token))
    return "".join(lines)


def renamed(chunk):
    kind, name = declared(chunk)
    if not name or kind == "implementation":
        return None
    new_name = name[:-1] + ' swept"' if name.startswith('"') else name + "_swept"
    return with_header(chunk, lambda line: line.replace(name, new_name, 1))


def alter_rename(base):
    return None, edit_chunk(base, ["function", "record", "enum", "type", "capability", "trait", "test"], renamed, True)


def alter_rename_stable(base):
    picked = base.pick_any(["function", "record", "enum", "type", "capability", "trait"])
    if picked is None:
        return None
    path, position, chunk = picked
    stable = add_stable(chunk, "sweep.renamed")
    before = base.replaced(path, position, stable)
    after_chunk = renamed(stable)
    return before, None if after_chunk is None else base.replaced(path, position, after_chunk)


def alter_move_stable(base):
    found = [entry for entry in base.chunks() if declared(entry[2])[0] not in ("test", "implementation", "")]
    if len(found) < 2:
        return None
    first, second = found[0], found[1]
    before = base.replaced(first[0], first[1], add_stable(first[2], "sweep.moved"))
    after = base.replaced(second[0], second[1], add_stable(second[2], "sweep.moved"))
    return before, after


def alter_remove(base):
    picked = base.pick(None, True) or base.pick(["test"]) or base.pick()
    if picked is None:
        return None
    return None, base.replaced(picked[0], picked[1], None)


def alter_add(base):
    if not base.files:
        return None
    path = sorted(base.files)[0]
    copy = Version(base.files, base.manifest)
    text = copy.files[path]
    copy.files[path] = text + ("" if text.endswith("\n") else "\n") + (
        "\n/// Added by the sweep.\npublic function added_by_sweep(value: Int64) -> Int64 effects { pure } {\n"
        "    return value + 1\n}\n")
    return None, copy


def alter_reorder(base):
    for path in sorted(base.files):
        head, chunks = split_declarations(base.files[path])
        if len(chunks) >= 2:
            copy = Version(base.files, base.manifest)
            chunks = [chunk if chunk.endswith("\n") else chunk + "\n" for chunk in chunks]
            copy.files[path] = head + "".join(reversed(chunks))
            return None, copy
    return None


def alter_body(base):
    return None, edit_chunk(base, ["function", "capability", "implementation"],
        lambda chunk: re.sub(r"^(\s+return )(\S.*)$", r"\1(\2)", chunk, count=1, flags=re.MULTILINE),
        having=r"^\s+return \S")


def alter_comment(base):
    return None, edit_chunk(base, ["function", "test"],
        lambda chunk: re.sub(r"^(\s+)(return\b.*)$", r"\1// A comment from the sweep.\n\1\2", chunk, count=1,
            flags=re.MULTILINE),
        having=r"^\s+return\b")


def alter_doc(base):
    def change(chunk):
        if re.search(r"^///", chunk, re.MULTILINE):
            return re.sub(r"^(///.*)$", r"\1 Edited by the sweep.", chunk, count=1, flags=re.MULTILINE)
        return "/// Documented by the sweep.\n" + chunk
    return None, edit_chunk(base, None, change)


def alter_requires(base):
    def change(chunk):
        if re.search(r"^requires \{\s*$", chunk, re.MULTILINE):
            return re.sub(r"^(requires \{\s*)$", r"\1\n    true", chunk, count=1, flags=re.MULTILINE)
        if "requires { " in chunk:
            return chunk.replace("requires { ", "requires { true, ", 1)
        return with_header(chunk, lambda line: re.sub(r"(effects \{[^{}]*\}) \{$", r"\1 requires { 0 < 1 } {", line))
    return None, edit_chunk(base, ["function"], change)


def alter_ensures(base):
    def change(chunk):
        if re.search(r"^ensures \{\s*$", chunk, re.MULTILINE):
            return re.sub(r"^(ensures \{\s*)$", r"\1\n    true", chunk, count=1, flags=re.MULTILINE)
        if "ensures { " in chunk:
            return chunk.replace("ensures { ", "ensures { 1 > 0, ", 1)
        return with_header(chunk, lambda line: re.sub(r"(effects \{[^{}]*\}) \{$", r"\1 ensures { true } {", line))
    return None, edit_chunk(base, ["function"], change)


def alter_fails(base):
    def change(chunk):
        found = re.search(r"^fails \{\n((?:    .*\n){2,})\}", chunk, re.MULTILINE)
        if not found:
            return None
        lines = found.group(1).splitlines(keepends=True)
        lines[0], lines[1] = lines[1], lines[0]
        return chunk[:found.start(1)] + "".join(lines) + chunk[found.end(1):]
    return None, edit_chunk(base, ["function"], change, having=r"^fails \{\n")


def alter_effects(base):
    return None, edit_chunk(base, ["function"],
        lambda chunk: chunk.replace("effects { pure }", "effects { panic }", 1), True, r"effects \{ pure \}")


def alter_signature(base):
    return None, edit_chunk(base, ["function"],
        lambda chunk: with_header(chunk, lambda line: re.sub(r"(function \w+(?:<[^>]*>)?)\((\)?)",
            lambda match: match.group(1) + ("(swept: Int64)" if match.group(2) else "(swept: Int64, "), line, count=1)),
        True)


def alter_capability(base):
    return None, edit_chunk(base, ["function"],
        lambda chunk: with_header(chunk, lambda line: re.sub(r"(function \w+(?:<[^>]*>)?)\((\)?)",
            lambda match: match.group(1) + ("(swept: borrow capability Console)" if match.group(2)
                else "(swept: borrow capability Console, "), line, count=1)),
        True)


def alter_field(base):
    def change(chunk):
        found = re.search(r"\{\n((?:    \w+: .*\n){2,})", chunk)
        if found:
            lines = found.group(1).splitlines(keepends=True)
            lines[0], lines[1] = lines[1], lines[0]
            return chunk[:found.start(1)] + "".join(lines) + chunk[found.end(1):]
        return with_header(chunk, lambda line: line.replace("{ ", "{ swept: Int64, ", 1) if "{ " in line
            else line.replace("{\n", "{\n    swept: Int64,\n", 1))
    return None, edit_chunk(base, ["record"], change)


def alter_variant(base):
    def change(chunk):
        return with_header(chunk, lambda line: line.replace("{ ", "{ swept, ", 1) if "{ " in line
            else line.replace("{\n", "{\n    swept,\n", 1))
    return None, edit_chunk(base, ["enum"], change)


def alter_predicate(base):
    return None, edit_chunk(base, ["type"], lambda chunk: chunk.replace(" where ", " where true && ", 1),
        having=r" where ")


def alter_visibility(base):
    def change(chunk):
        return with_header(chunk, lambda line: line[len("public "):] if line.startswith("public ")
            else "public " + line)
    return None, edit_chunk(base, ["function", "record", "enum", "type", "capability", "trait"], change)


def boundary_lines(manifest):
    return [line for line in manifest.splitlines() if re.match(r"\s*(confine|deny)\b", line)]


def with_manifest(base, manifest):
    copy = Version(base.files, base.manifest)
    copy.manifest = manifest
    return copy


def alter_boundaries_reordered(base):
    if base.manifest is None or len(boundary_lines(base.manifest)) < 2:
        return None
    lines = base.manifest.splitlines(keepends=True)
    others = [line for line in lines if not re.match(r"\s*(confine|deny)\b", line)]
    bounds = [line if line.endswith("\n") else line + "\n" for line in lines if re.match(r"\s*(confine|deny)\b", line)]
    return None, with_manifest(base, "".join(others) + "\n" + "".join(reversed(bounds)))


def alter_boundaries_rewritten(base):
    """The same meaning written otherwise: a line's capabilities on lines of
    their own, or its places in another order."""
    if base.manifest is None:
        return None
    for line in boundary_lines(base.manifest):
        found = re.match(r"(\s*)(confine|deny)\s+(.*?)\s+(to|in)\s+(.*)$", line)
        if not found:
            continue
        indent, word, capabilities, joint, places = found.groups()
        capabilities = [item.strip() for item in capabilities.split(",")]
        places = [item.strip() for item in places.split(",")]
        if len(capabilities) > 1:
            text = "\n".join("%s%s %s %s %s" % (indent, word, item, joint, ", ".join(places)) for item in capabilities)
        elif len(places) > 1:
            text = "%s%s %s %s   %s" % (indent, word, capabilities[0], joint, ",  ".join(reversed(places)))
        else:
            text = "%s%s  %s  %s  %s" % (indent, word, capabilities[0], joint, places[0])
        return None, with_manifest(base, base.manifest.replace(line, text, 1))
    return None


def alter_boundaries_changed(base):
    """A different meaning: the first line taken away, or for a manifest
    without lines, a line that denies Configuration in the first module."""
    if base.manifest is not None and boundary_lines(base.manifest):
        line = boundary_lines(base.manifest)[0]
        return None, with_manifest(base, base.manifest.replace(line + "\n", "", 1).replace(line, "", 1))
    if not base.files or "" in base.files:
        return None
    found = re.search(r"^module\s+([\w.]+)", base.files[sorted(base.files)[0]], re.MULTILINE)
    if not found:
        return None
    manifest = base.manifest or ""
    if manifest and not manifest.endswith("\n"):
        manifest += "\n"
    return None, with_manifest(base, manifest + "deny Configuration in %s\n" % found.group(1))


def alter_boundaries_place(base):
    """A place added to the first line."""
    if base.manifest is None or not boundary_lines(base.manifest):
        return None
    line = boundary_lines(base.manifest)[0]
    found = re.search(r"^module\s+([\w.]+)", base.files[sorted(base.files)[-1]], re.MULTILINE) if base.files else None
    if not found:
        return None
    return None, with_manifest(base, base.manifest.replace(line, line + ", " + found.group(1), 1))


ALTERATIONS = [
    ("rename", alter_rename),
    ("rename-stable", alter_rename_stable),
    ("move-stable", alter_move_stable),
    ("remove", alter_remove),
    ("add", alter_add),
    ("reorder", alter_reorder),
    ("body", alter_body),
    ("doc", alter_doc),
    ("comment", alter_comment),
    ("requires", alter_requires),
    ("ensures", alter_ensures),
    ("fails", alter_fails),
    ("effects", alter_effects),
    ("signature", alter_signature),
    ("capability", alter_capability),
    ("field", alter_field),
    ("variant", alter_variant),
    ("predicate", alter_predicate),
    ("visibility", alter_visibility),
    ("boundaries-reordered", alter_boundaries_reordered),
    ("boundaries-rewritten", alter_boundaries_rewritten),
    ("boundaries-changed", alter_boundaries_changed),
    ("boundaries-place", alter_boundaries_place),
]

DIFF_MODES = [[], ["--source"], ["--no-source"]]


def materialize(unit, version, target):
    """A copy of unit at target with version's files and manifest."""
    if os.path.isfile(unit):
        os.makedirs(os.path.dirname(target), exist_ok=True)
        with open(target, "w", encoding="utf-8", errors="surrogateescape") as handle:
            handle.write(version.files[""])
        return target
    shutil.copytree(unit, target, symlinks=True)
    for path, text in version.files.items():
        with open(os.path.join(target, path), "w", encoding="utf-8", errors="surrogateescape") as handle:
            handle.write(text)
    manifest = os.path.join(target, "bone.package")
    if version.manifest is None:
        if os.path.exists(manifest):
            os.remove(manifest)
    else:
        with open(manifest, "w", encoding="utf-8", errors="surrogateescape") as handle:
            handle.write(version.manifest)
    return target


DIFF_WORK = []


def diff_cases(old, unit_list, limit):
    """Every unit against itself, against altered copies of itself in both
    directions, neighboring units against each other, and the error paths.
    Small units (tests/programs) get a rotating share of the alterations,
    and compiler/ a few, as it takes seconds to check; each run takes one
    choice of source lines in turn, but those of examples/ take all three."""
    work = tempfile.mkdtemp(prefix="bone-diff-cases-")
    DIFF_WORK.append(work)
    import atexit
    atexit.register(shutil.rmtree, work, True)
    cases = []
    counter = 0
    for number, unit in enumerate(unit_list):
        name = os.path.relpath(unit, REPO)
        heavy = os.path.basename(unit) == "compiler"
        small = name.startswith(os.path.join("tests", "programs"))
        cases.append(Case("diff %s itself %s" % (name, DIFF_MODES[number % 3]),
            ["diff"] + DIFF_MODES[number % 3] + [unit, unit]))
        files, manifest = package_files(unit)
        base = Version(files, manifest)
        chosen = ALTERATIONS
        if heavy:
            chosen = [entry for entry in ALTERATIONS if entry[0] in ("rename", "body", "capability")]
        elif small:
            share = 3
            start = (number * share) % len(ALTERATIONS)
            rotated = (ALTERATIONS + ALTERATIONS)[start:start + share]
            chosen = rotated + [entry for entry in ALTERATIONS
                if entry[0].startswith("boundaries") and entry not in rotated]
        for label, alter in chosen:
            try:
                made = alter(base)
            except (IndexError, KeyError, ValueError):
                made = None
            if made is None or made[1] is None:
                continue
            before, after = made
            directory = os.path.join(work, "%d-%s" % (number, label))
            target = os.path.basename(unit.rstrip("/"))
            first = unit if before is None else materialize(unit, before, os.path.join(directory, "before", target))
            second = materialize(unit, after, os.path.join(directory, "after", target))
            for direction, (left, right) in enumerate(((first, second), (second, first))):
                modes = DIFF_MODES if name.startswith("examples") else [DIFF_MODES[(counter + direction) % 3]]
                for mode in modes:
                    cases.append(Case("diff %s %s %s %s" % (name, label, ("forward", "backward")[direction], mode),
                        ["diff"] + mode + [left, right]))
            counter += 1
    # Neighboring units against each other.
    for number in range(0, len(unit_list) - 1, 7):
        left, right = unit_list[number], unit_list[number + 1]
        if os.path.basename(left) == "compiler" or os.path.basename(right) == "compiler":
            continue
        cases.append(Case("diff %s %s" % (os.path.relpath(left, REPO), os.path.relpath(right, REPO)),
            ["diff", "--no-source", left, right]))
    # The error paths.
    valid = os.path.join(REPO, "tests", "valid.bone")
    invalid = os.path.join(REPO, "tests", "invalid_type.bone")
    unresolved = os.path.join(REPO, "tests", "unresolved.bone")
    missing = os.path.join(REPO, "tests", "missing.bone")
    package = os.path.join(REPO, "tests", "diff_cli", "old")
    for arguments in [
        [invalid, valid], [valid, invalid], [invalid, invalid], [unresolved, package], [package, unresolved],
        [valid, missing], [missing, valid], [missing, missing], [missing, invalid], [package, os.path.join(REPO, "tests", "diff_cli", "expected")],
        ["--no-behavior", invalid, missing], ["--seed", "7", valid, valid], ["--seed=7", valid, valid],
        [], [valid], [valid, valid, valid], ["--bogus", valid, valid], [valid, "--no-source", valid],
        ["--seed"], ["--seed", "x", valid, valid], ["--seed", "-1", valid, valid], ["-", valid], [valid, "-"],
        ["--source", "--no-source", valid, package], ["--no-source", "--source", valid, package],
        ["--no-behavior", "--no-behavior", package, package], ["--", valid, valid], [valid, ""],
    ]:
        cases.append(Case("diff error %s" % " ".join(os.path.relpath(item, REPO) if item.startswith("/") else item
            for item in arguments), ["diff"] + arguments))
    return cases


# ---- bone contracts ----------------------------------------------------------

CONTRACTS_OPTIONS = [
    [], ["--all"], ["--targets"], ["--stats"], ["--all", "--targets", "--stats"],
    ["--targets", "--stats", "--diagnostic-format=json"], ["--seed", "7", "--diagnostic-format=human"],
]

# Appended to a file of an altered copy: conditions that say nothing, a
# refined type that states them, and a public function with no
# postcondition.
CONTRACTS_PROBE = """
/// A refined type the probes restate.
public type ProbeCount = refined Int64 where self > 0 && self <= 1000

public function probe_constant(value: Int64) -> Int64
effects { pure }
requires { 1 + 1 == 2 }
ensures {
    true
    result == value
}
{
    return value
}

public function probe_restated(count: ProbeCount, other: ProbeCount) -> ProbeCount
effects { pure }
requires {
    count.value > 0 && (other.value <= 1000)
    count.value >= -5 && other.value != 0
    (-3 < count.value)
    5000 > (count).value
}
ensures { result.value != 0 && result.value < 5000 }
{
    return count
}

public function probe_unchecked(value: inout Int64) -> () effects { pure } {
    // A comment alone on its line.
    value = value + 1 // and one after code
}

public record ProbePair { low: Int64, high: Int64 }

public type ProbeRange = refined ProbePair where self.low <= self.high && true

public function probe_range(range: ProbeRange, flag: Bool, count: ProbeCount) -> ProbeRange
effects { pure }
requires {
    range.value.low <= range.value.high
    true && range.value.low <= range.value.high
    flag
    range.value.low <= range.value.high && count.value > 0
    count.value == 3 || count.value != 2000
}
ensures { result.value.low <= result.value.high && range.value.low <= range.value.high }
{
    return range
}
"""


def contracts_files(root):
    """The .bone files of a package or lone file, sorted."""
    if os.path.isfile(root):
        return [root]
    found = []
    for directory, _, files in os.walk(root):
        for name in files:
            if name.endswith(".bone"):
                found.append(os.path.join(directory, name))
    return sorted(found)


def contracts_alter(path, edit):
    with open(path, "rb") as handle:
        text = handle.read().decode("utf-8", "replace")
    changed = edit(text)
    with open(path, "wb") as handle:
        handle.write(changed.encode("utf-8"))


def contracts_variants(unit, work, found):
    """Altered copies of a unit, each a path in work."""
    made = []
    name = os.path.basename(unit.rstrip("/"))

    def copy(label):
        target = os.path.join(work, label, name)
        os.makedirs(os.path.dirname(target))
        if os.path.isdir(unit):
            shutil.copytree(unit, target, symlinks=True)
        else:
            shutil.copy2(unit, target)
        return target

    edits = {
        "public": lambda text: re.sub(r"(?m)^(function|record|enum|type|capability|trait) ", r"public \1 ", text),
        "private": lambda text: re.sub(r"(?m)^public (function|record|enum|type|capability|trait) ", r"\1 ", text),
        "first private": lambda text: re.sub(r"(?ms)^public (function .*\Z)", r"\1", text),
        "commented": lambda text: re.sub(r"(?m)\{\n", "{\n// a comment alone on its line\n", text)
            .replace("\npublic function ", "\n/// A doc line.\n/* lead */ public function "),
    }
    for label, edit in edits.items():
        target = copy(label)
        for path in contracts_files(target):
            contracts_alter(path, edit)
        made.append((label, target))
    modules = [path.partition("::")[0] for _, path, _, _ in found]
    for label, probe in (("probe", CONTRACTS_PROBE),):
        target = copy(label)
        files = contracts_files(target)
        for path in files:
            with open(path, "rb") as handle:
                declared = re.match(rb"\s*module\s+([\w.]+)", handle.read())
            if modules and declared and declared.group(1).decode() == modules[0]:
                files = [path]
                break
        if files:
            contracts_alter(files[0], lambda text: text.rstrip("\n") + "\n" + probe)
        made.append((label, target))
    manifest = os.path.join(unit, "bone.package")
    if os.path.isfile(manifest):
        target = copy("boundaries")
        first = modules[0] if modules else "nothing"
        last = modules[-1] if modules else "nothing"
        with open(os.path.join(target, "bone.package"), "a") as handle:
            handle.write("confine Console to %s,   %s.*\ndeny  Console,Directory in %s\n" % (first, last, last))
        made.append(("boundaries", target))
    return made


def contracts_cases(old, unit_list, limit):
    cases = []
    work = tempfile.mkdtemp(prefix="bone-contracts-")
    import atexit
    atexit.register(shutil.rmtree, work, True)
    for arguments in ([], ["--all"], ["--calls"], ["--evidence", REPO], ["--seed", "-1", REPO], ["--bogus", REPO],
            ["--all", REPO, "x::y"], ["--calls", REPO], [os.path.join(REPO, "nothing-here")],
            ["--diagnostic-format=json", os.path.join(REPO, "nothing-here")],
            ["--stats", "--diagnostic-format=json", os.path.join(REPO, "tests", "invalid_type.bone")]):
        cases.append(Case("contracts %s" % " ".join(arguments), ["contracts"] + arguments))
    chooser = random.Random(1)
    for position, unit in enumerate(unit_list):
        name = os.path.relpath(unit, REPO)
        large = os.path.basename(unit) == "compiler"
        found = targets_of(old, unit)
        options = [["--stats"], ["--all", "--targets", "--stats"]] if large else CONTRACTS_OPTIONS
        for option in options:
            cases.append(Case("contracts %s %s" % (" ".join(option), name), ["contracts"] + option + [unit]))
        if found:
            paths = [path for _, path, _, _ in found]
            picked = chooser.sample(found, min(len(found), 2 if large else 3))
            selections = [[kind + " " + path] for kind, path, _, _ in picked]
            selections.append([identity for _, _, identity, _ in picked])
            if not large:
                module = paths[0].partition("::")[0]
                selections.append([paths[0], module + "::nothing"])
                selections.append(["nothing"])
                ambiguous = sorted(set(path for path in paths if paths.count(path) > 1))
                if ambiguous:
                    selections.append([ambiguous[0]])
            for selection in selections:
                for calls in ([], ["--calls", "--stats"]) if not large else (["--calls", "--targets"],):
                    cases.append(Case("contracts %s %s %s" % (" ".join(calls), name, selection),
                        ["contracts"] + calls + [unit] + selection))
        if large:
            continue
        for label, target in contracts_variants(unit, os.path.join(work, str(position)), found):
            for option in (["--all", "--targets", "--stats"], ["--stats", "--diagnostic-format=json"]):
                cases.append(Case("contracts %s %s (%s)" % (" ".join(option), name, label),
                    ["contracts"] + option + [target]))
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


MERGE_MADE = {}


def merge_variants(unit_list, limit):
    """merge_variants_made, once for merge and merge-file alike."""
    key = (tuple(unit_list), limit)
    if key not in MERGE_MADE:
        MERGE_MADE[key] = merge_variants_made(unit_list, limit)
    return MERGE_MADE[key]


def merge_variants_made(unit_list, limit):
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
    "patch": patch_cases,
    "merge": merge_cases,
    "merge-file": merge_file_cases,
    "diff": diff_cases,
    "contracts": contracts_cases,
}


KIND_WORDS = {"record", "enum", "type", "capability", "function", "trait", "implementation", "test",
    "no", "module", "nothing"}


def kind_of(label, names):
    """The kind of a case: its label without the unit, file, declaration
    and identity it names."""
    for name in names:
        label = label.replace(name, "_")
    tool = label.split()[0]
    words = []
    for word in re.sub(r"[\[\]',]", " ", label).split()[1:]:
        bare = word.strip("():")
        if ":" in bare or "/" in bare or "." in bare or re.fullmatch(r"[0-9a-f]{16,}|\d+", bare) \
                or tool in ("show", "contracts") and re.fullmatch(r"[A-Za-z_]\w*", bare) and bare not in KIND_WORDS:
            word = word.replace(bare, "_") if bare else word
        if not (word == "_" and words and words[-1] == "_"):
            words.append(word)
    return " ".join([tool] + words)


def every_nth(cases, every, unit_list):
    names = sorted({os.path.relpath(unit, REPO) for unit in unit_list}, key=len, reverse=True)
    seen = {}
    chosen = []
    for case in cases:
        kind = kind_of(case.label, names)
        count = seen.get(kind, 0)
        seen[kind] = count + 1
        if count % every == 0:
            chosen.append(case)
    return chosen, len(seen)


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
    parser.add_argument("--every", type=int, default=1,
        help="run the first and every Nth case of each kind")
    parser.add_argument("--list", action="store_true", help="print the cases and run nothing")
    arguments = parser.parse_args()
    old = os.path.abspath(arguments.old)
    new = os.path.abspath(arguments.new)
    work = arguments.work or tempfile.mkdtemp(prefix="bone-compare-")
    os.makedirs(work, exist_ok=True)
    unit_list = units(arguments.sample)
    cases = []
    for tool in arguments.tools.split(","):
        made = TOOLS[tool](old, unit_list, arguments.limit)
        chosen, kinds = every_nth(made, arguments.every, unit_list)
        print("%s: %d runs of %d, %d kinds" % (tool, len(chosen), len(made), kinds), flush=True)
        cases += chosen
    if arguments.list:
        for case in cases:
            print(case.label)
        cases = []
    differences = []
    with concurrent.futures.ThreadPoolExecutor(arguments.jobs) as pool:
        for difference in pool.map(lambda case: run_case(case, old, new, work), cases):
            if difference is not None:
                differences.append(difference)
                print(difference, flush=True)
    print("%d runs, %d differ" % (len(cases), len(differences)))
    shutil.rmtree(work, ignore_errors=True)
    for directory in PATCHES:
        shutil.rmtree(directory, ignore_errors=True)
    for variants in MERGE_VARIANTS:
        shutil.rmtree(variants, ignore_errors=True)
    return 1 if differences else 0


if __name__ == "__main__":
    sys.exit(main())
