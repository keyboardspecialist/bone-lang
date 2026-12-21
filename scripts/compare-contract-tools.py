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


TOOLS = {
    "show": show_cases,
    "patch": patch_cases,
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
    for directory in PATCHES:
        shutil.rmtree(directory, ignore_errors=True)
    return 1 if differences else 0


if __name__ == "__main__":
    sys.exit(main())
