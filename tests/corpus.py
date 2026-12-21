"""The Bone sources the front end is tested on, and the altered copies of
them that make it report what the sources as they are do not.

A unit is what `bone check` takes, a file or a package's directory, named by
its path below the root of a tree. The trees are the repository as it is and
copies of it below a temporary directory in which every Bone file but the
prelude is altered:

    corpus      the files as they are
    unimported  each file without its first `use` line
    doubled     each file with its last declaration written twice
    retyped     each file with its first Int64 written Bool
    quoted      each file with its first `true` a text
    armless     each file without the last arm of its first one-line match

An altered tree has only the units that the alteration changes.

For the formatter and the parser each file is altered twice: without its
middle line, and cut off after two thirds of its lines.
"""

import contextlib
import glob
import os
import re
import shutil
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PRELUDE = "prelude/prelude.bone"

DECLARATION = re.compile(rb"^(@|public |private |function |record |enum |type |capability |trait "
                         rb"|implementation |test )")


def of_the_compiler(unit):
    """Whether what a unit says depends on compiler/: compiler/ itself, its
    files, and the example that takes it as a dependency."""
    return unit.split("/")[0] == "compiler" or unit == "examples/lexer" or unit.startswith("examples/lexer/")


def files(root=ROOT):
    """The Bone files of the program corpus, the examples and compiler/, and
    the prelude."""
    paths = (glob.glob(os.path.join(root, "tests", "programs", "*", "*.bone"))
             + glob.glob(os.path.join(root, "tests", "programs", "*", "*", "*.bone"))
             + glob.glob(os.path.join(root, "examples", "*", "*.bone"))
             + glob.glob(os.path.join(root, "compiler", "*.bone"))
             + [os.path.join(root, *PRELUDE.split("/"))])
    return sorted(os.path.relpath(path, root) for path in paths)


def packages(root=ROOT):
    """The directories of the corpus and the examples that hold Bone files or
    a manifest, and compiler/."""
    found = {"compiler"}
    for top in ("tests/programs", "examples"):
        for directory, _, names in os.walk(os.path.join(root, top)):
            # A package's directory may hold no Bone file of its own, only
            # a manifest and subdirectories.
            if "bone.package" in names or any(name.endswith(".bone") for name in names):
                found.add(os.path.relpath(directory, root))
    return sorted(found)


def without_import(text):
    """text without its first `use` line, so that what it imports is not
    found."""
    lines = text.split(b"\n")
    for index, line in enumerate(lines):
        if line.startswith(b"use "):
            return b"\n".join(lines[:index] + lines[index + 1:])
    return text


def doubled(text):
    """text with its last declaration written twice, so that its name and
    identity are taken."""
    lines = text.split(b"\n")
    for index in range(len(lines) - 1, -1, -1):
        if DECLARATION.match(lines[index]) and (index == 0 or not DECLARATION.match(lines[index - 1])):
            return text + b"\n" + b"\n".join(lines[index:])
    return text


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


# Each tree's label and how its files are altered.
TREES = [
    ("corpus", None),
    ("unimported", without_import),
    ("doubled", doubled),
    ("retyped", retyped),
    ("quoted", quoted),
    ("armless", without_last_arm),
]


@contextlib.contextmanager
def tree(label, change):
    """The root of a tree: the repository, or a temporary copy of what the
    units are made of, each file altered by change but the prelude."""
    if change is None:
        yield ROOT
        return
    with tempfile.TemporaryDirectory(prefix="bone-" + label + "-") as root:
        for top in ("tests/programs", "examples", "compiler"):
            shutil.copytree(os.path.join(ROOT, top), os.path.join(root, top),
                            ignore=shutil.ignore_patterns("*.stdout", "*.stderr", "*.json"))
            for below, _, names in os.walk(os.path.join(root, top)):
                for name in names:
                    if name.endswith(".bone"):
                        full = os.path.join(below, name)
                        with open(full, "rb") as handle:
                            text = handle.read()
                        with open(full, "wb") as handle:
                            handle.write(change(text))
        prelude = os.path.join(root, *PRELUDE.split("/"))
        os.makedirs(os.path.dirname(prelude))
        shutil.copy(os.path.join(ROOT, *PRELUDE.split("/")), prelude)
        yield root


def sources(root, unit):
    """The path and the bytes of each Bone file of a unit below root."""
    path = os.path.join(root, unit)
    if os.path.isfile(path):
        names = [path]
    else:
        names = sorted(os.path.join(below, name) for below, _, found in os.walk(path)
                       for name in found if name.endswith(".bone"))
    read = []
    for name in names:
        with open(name, "rb") as handle:
            read.append((os.path.relpath(name, root), handle.read()))
    return read


def units(root):
    """The units of a tree, its files and its packages: in an altered one,
    those with a file that differs from the repository's."""
    found = files(root) + packages(root)
    if root == ROOT:
        return found
    return [unit for unit in found if sources(root, unit) != sources(ROOT, unit)]


def cut_copies(directory, paths):
    """Writes two altered copies of each file below the repository to
    directory, which mostly do not parse: one without its middle line, one
    cut off after two thirds of its lines. A dict from each copy's name to
    the file it was made from."""
    names = {}
    for path in paths:
        with open(os.path.join(ROOT, path), "rb") as handle:
            lines = handle.read().split(b"\n")
        if len(lines) < 4:
            continue
        stem = path.replace(os.sep, "__")[:-len(".bone")]
        middle = len(lines) // 2
        for suffix, text in [("dropped", lines[:middle] + lines[middle + 1:]),
                             ("cut", lines[:2 * len(lines) // 3])]:
            name = f"{stem}.{suffix}.bone"
            with open(os.path.join(directory, name), "wb") as handle:
                handle.write(b"\n".join(text))
            names[name] = path
    return names
