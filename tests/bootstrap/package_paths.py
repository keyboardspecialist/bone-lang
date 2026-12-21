#!/usr/bin/env python3
"""Who gets PackagePaths from the host (docs/design/compiler-host.md,
section 5): the module `bone` embeds, and no other.

    package_paths.py --bone build/bone --module build/bootstrap/b.wasm
                     --embedded build/bootstrap/e.wasm

--module is compiler/ built as a program, which has the hidden mode
--build-embedded, and --embedded the module `bone` embeds. That the embedded
module does get it is what cli_package_symbolic_links and every package with
a dependency show.
"""

import argparse
import os
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

UNSUPPLIED = "error [BONE-RUN-003]"
UNKNOWN_IMPORT = "unknown import: `bone::PackagePaths.resolve` has not been defined"

COPY = """
record Refused { reason: Text }

capability PackagePaths {
    function resolve(path: Text) -> Text
    effects { package_paths.resolve<Self>, fails<Refused> }
}
"""

# Takes a PackagePaths from the host. It writes before it resolves, so that
# its output shows whether any of it ran.
TAKES = """
@entry
public function main(console: capability Console, package_paths: capability PackagePaths) -> ()
effects { console.write<console>, package_paths.resolve<package_paths> }
{
    console.write("started\\n")
    console.write(try package_paths.resolve("/tmp") recover { refused: Refused => { refused.reason } })
}
"""

IMPORTS = "use compiler.host.{PackagePaths, Refused}\n"

# Implements the interface of compiler/ in Bone.
IMPLEMENTS = """
capability Mine: PackagePaths {
    function resolve(path: Text) -> Text effects { pure } { return "/mine" + path }
}

function shown(package_paths: borrow capability PackagePaths) -> Text
effects { package_paths.resolve<package_paths> }
{
    return try package_paths.resolve("/tmp/..") recover { refused: Refused => { refused.reason } }
}

@entry
public function main(console: capability Console) -> () effects { console.write<console> } {
    console.write(shown(Mine {}))
}
"""


def number(value):
    """value in LEB128, for the small numbers here."""
    assert 0 <= value < 1 << 14
    return bytes([value]) if value < 0x80 else bytes([value & 0x7f | 0x80, value >> 7])


def text(value):
    return number(len(value)) + value.encode()


def section(identity, contents):
    return bytes([identity]) + number(len(contents)) + contents


def by_hand(imports):
    """A module written byte by byte (docs/wasm-backend.md, Module interface)
    that claims to be the compiler `bone` embeds: its entry point main takes a
    PackagePaths and returns 7. With imports it imports the operation, and
    calls it first."""
    i64 = b"\x7e"
    types = [b"\x60\x01" + i64 + b"\x01" + i64, b"\x60\x02" + i64 + i64 + b"\x01" + i64]
    imported = text("bone") + text("PackagePaths.resolve") + b"\x00\x01"
    # local.get 0, i64.const 0, call 0, drop; then i64.const 7.
    body = b"\x00" + (b"\x20\x00\x42\x00\x10\x00\x1a" if imports else b"") + b"\x42\x07\x0b"
    globals_ = [("bone_failure_code", 0x7f), ("bone_failure_span_start", 0x7e),
                ("bone_failure_span_end", 0x7e), ("bone_failure_message", 0x7e),
                ("bone_call_depth_limit", 0x7e)]
    # Its own function, 1 when function 0 is the import, serves as bone_alloc too.
    own = 1 if imports else 0
    exports = [text("main") + b"\x00" + number(own), text("bone_alloc") + b"\x00" + number(own),
               text("memory") + b"\x02\x00"]
    exports += [text(name) + b"\x03" + number(index) for index, (name, _) in enumerate(globals_)]
    path = "compiler/embedded/main.bone"
    description = (number(3) + text(path) + text("main") + number(0) + number(1) + number(256)
                   + number(1) + text("package_paths") + number(0)
                   + number(1) + number(11) + text("PackagePaths") + text("PackagePaths") + number(0)
                   + number(1) + text(path) + number(0) + number(0) + number(0) + number(0))
    return (b"\x00asm\x01\x00\x00\x00"
            + section(1, number(2) + types[0] + types[1])
            + (section(2, number(1) + imported) if imports else b"")
            + section(3, number(1) + number(0))
            + section(5, number(1) + b"\x00\x01")
            + section(6, number(len(globals_)) + b"".join(
                bytes([kind, 1, 0x41 if kind == 0x7f else 0x42, 0, 0x0b]) for _, kind in globals_))
            + section(7, number(len(exports)) + b"".join(exports))
            + section(10, number(1) + number(len(body)) + body)
            + section(0, text("bone") + description))


class Checks:
    def __init__(self, bone, module, directory):
        self.bone = bone
        self.module = module
        self.directory = directory
        self.failures = 0

    def bone_says(self, what, arguments, status, output="", errors=""):
        """`bone ARGUMENTS` exits with status, prints exactly output, unless
        it is None, and says errors on standard error."""
        done = subprocess.run([self.bone] + arguments, cwd=self.directory, capture_output=True, text=True)
        if done.returncode != status or output not in (None, done.stdout) or errors not in done.stderr:
            self.failures += 1
            print(f"{what}: bone {' '.join(arguments)} exited with {done.returncode}, printed "
                  f"{done.stdout!r} and said {done.stderr!r}; expected {status}, {output!r} and {errors!r}",
                  file=sys.stderr)

    def program(self, name, source, depends=False):
        """The package name, of one module, which may depend on compiler/."""
        path = os.path.join(self.directory, name)
        os.mkdir(path)
        with open(os.path.join(path, "main.bone"), "w", encoding="utf-8") as handle:
            handle.write("module main\n\n" + source)
        if depends:
            with open(os.path.join(path, "bone.package"), "w", encoding="utf-8") as handle:
                handle.write(f'dependency compiler = "{ROOT}/compiler"\n')

    def refused_entry(self, name):
        """The program checks, and neither command starts its entry point."""
        self.bone_says(name, ["check", name], 0, output=None)
        self.bone_says(name, ["build", name, "-o", name + ".wasm"], 1, errors="the host supplies only the capabilities")
        self.bone_says(name, ["run", name], 1, errors=UNSUPPLIED)
        if os.path.exists(os.path.join(self.directory, name + ".wasm")):
            self.failures += 1
            print(f"{name}: bone build wrote a module", file=sys.stderr)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    parser.add_argument("--bone", required=True)
    parser.add_argument("--module", required=True)
    parser.add_argument("--embedded", required=True)
    options = parser.parse_args()
    with tempfile.TemporaryDirectory() as directory:
        checks = Checks(os.path.abspath(options.bone), os.path.abspath(options.module), directory)

        checks.program("unnamed", TAKES)
        checks.bone_says("the name alone", ["check", "unnamed"], 1, errors="error[BONE-TYPE-009]")
        checks.program("built", IMPORTS + "\nfunction make() -> capability PackagePaths { return PackagePaths {} }\n",
                       depends=True)
        checks.bone_says("an interface built", ["check", "built"], 1, errors="error[BONE-TYPE-015]")

        checks.program("copied", COPY + TAKES)
        checks.refused_entry("copied")
        checks.program("imported", IMPORTS + TAKES, depends=True)
        checks.refused_entry("imported")
        checks.program("implemented", IMPORTS + IMPLEMENTS, depends=True)
        checks.bone_says("the interface implemented in Bone", ["run", "implemented"], 0, "/mine/tmp/..")

        # The hidden mode builds the module, and `bone run` stops before any
        # of its code runs.
        os.mkdir(os.path.join(directory, "out"))
        shutil.copy(os.path.join(ROOT, "prelude", "prelude.bone"), directory)
        checks.bone_says("the hidden mode",
                         ["run", checks.module, "--dir=source=.", "--dir=prelude=.", "--dir=out=out", "--",
                          "--build-embedded", "copied"], 0, output=None)
        checks.bone_says("a module of the hidden mode", ["run", "out/copied.wasm"], 1, errors=UNKNOWN_IMPORT)
        checks.bone_says("the embedded module itself",
                         ["run", os.path.abspath(options.embedded), "--dir=source=.", "--dir=prelude=.",
                          "--dir=out=out", "--", "--check", "copied"], 1, errors=UNKNOWN_IMPORT)

        for name, imports in (("plain", False), ("reaching", True)):
            with open(os.path.join(directory, name + ".wasm"), "wb") as handle:
                handle.write(by_hand(imports))
        checks.bone_says("a module written by hand", ["run", "plain.wasm"], 7)
        checks.bone_says("a module written by hand that imports the operation", ["run", "reaching.wasm"], 1,
                         errors=UNKNOWN_IMPORT)

        # The manifest of compiler/ keeps the capability to the modules that
        # load packages.
        shutil.copytree(os.path.join(ROOT, "compiler"), os.path.join(directory, "compiler"))
        path = os.path.join(directory, "compiler", "digest.bone")
        with open(path, encoding="utf-8") as handle:
            source = handle.read()
        with open(path, "w", encoding="utf-8") as handle:
            handle.write(source.replace("\n\n", "\n\nuse host.PackagePaths\n", 1)
                         + "\nfunction taking(package_paths: borrow capability PackagePaths) -> ()"
                           " effects { pure } { return () }\n")
        checks.bone_says("a module the manifest does not name", ["check", "compiler"], 1,
                         errors="error[BONE-BOUNDARY-001]")
    return 1 if checks.failures else 0


if __name__ == "__main__":
    sys.exit(main())
