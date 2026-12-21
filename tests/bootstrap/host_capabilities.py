#!/usr/bin/env python3
"""Who gets PackagePaths, ProbeModules and ProbeModule from the host
(docs/design/compiler-host.md, section 5): the module `bone` embeds, and no
other.

    host_capabilities.py --bone build/bone --module build/bootstrap/b.wasm
                         --embedded build/bootstrap/e.wasm

--module is compiler/ built as a program, which has the hidden mode
--build-embedded, and --embedded the module `bone` embeds. That the embedded
module does get them is what cli_package_symbolic_links and every package with
a dependency show, and tests/probes.
"""

import argparse
import os
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

UNSUPPLIED = "error [BONE-RUN-003]"
UNKNOWN_IMPORT = "unknown import: `bone::%s` has not been defined"

COPY = """
record Refused { reason: Text }

capability PackagePaths {
    function resolve(path: Text) -> Text
    effects { package_paths.resolve<Self>, fails<Refused> }
}

capability ProbeModule {
    function call(name: Text) -> Text
    effects { probe_modules.call<Self>, fails<Refused> }
}

capability ProbeModules {
    function load(contents: Bytes) -> capability ProbeModule
    authority { result derives_from Self }
    effects { probe_modules.load<Self>, fails<Refused> }
}
"""

# Takes a capability from the host. It writes before it uses it, so that its
# output shows whether any of it ran.
TAKES_PATHS = """
@entry
public function main(console: capability Console, package_paths: capability PackagePaths) -> ()
effects { console.write<console>, package_paths.resolve<package_paths> }
{
    console.write("started\\n")
    console.write(try package_paths.resolve("/tmp") recover { refused: Refused => { refused.reason } })
}
"""

TAKES_PROBES = """
@entry
public function main(console: capability Console, probe_modules: capability ProbeModules) -> ()
effects { console.write<console>, probe_modules.load<probe_modules> }
{
    console.write("started\\n")
    let loaded = try probe_modules.load([]) recover {
        refused: Refused => {
            console.write(refused.reason)
            return
        }
    }
    console.write("loaded\\n")
}
"""

# Implements the interfaces of compiler/ in Bone.
IMPLEMENTS_PATHS = """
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

IMPLEMENTS_PROBES = """
capability Mine: ProbeModules {
    function load(contents: Bytes) -> capability ProbeModule
    authority { result derives_from Self }
    effects { fails<Refused> }
    { fail Refused { reason = "mine: " + to_text(length(contents)) } }
}

function shown(probe_modules: borrow capability ProbeModules) -> Text
effects { probe_modules.load<probe_modules> }
{
    let loaded = try probe_modules.load([1, 2]) recover { refused: Refused => { return refused.reason } }
    return "loaded"
}

@entry
public function main(console: capability Console) -> () effects { console.write<console> } {
    console.write(shown(Mine {}))
}
"""


class Capability:
    """One of the capabilities a host root is, and what a program does with it."""

    def __init__(self, name, parameter, operation, uses, takes, implements, printed):
        self.name = name
        self.parameter = parameter
        # The first operation a program of these reaches.
        self.operation = operation
        self.uses = f"use compiler.host.{{{uses}}}\n"
        self.takes = takes
        self.implements = implements
        self.printed = printed


CAPABILITIES = [
    Capability("PackagePaths", "package_paths", "PackagePaths.resolve", "PackagePaths, Refused",
               TAKES_PATHS, IMPLEMENTS_PATHS, "/mine/tmp/.."),
    Capability("ProbeModules", "probe_modules", "ProbeModules.load", "ProbeModule, ProbeModules, Refused",
               TAKES_PROBES, IMPLEMENTS_PROBES, "mine: 2"),
]


def number(value):
    """value in LEB128, for the small numbers here."""
    assert 0 <= value < 1 << 14
    return bytes([value]) if value < 0x80 else bytes([value & 0x7f | 0x80, value >> 7])


def text(value):
    return number(len(value)) + value.encode()


def section(identity, contents):
    return bytes([identity]) + number(len(contents)) + contents


def by_hand(capability, parameter, operation):
    """A module written byte by byte (docs/wasm-backend.md, Module interface)
    that claims to be the compiler `bone` embeds: its entry point main takes the
    capability and returns 7. With an operation it imports it, and calls it
    first."""
    imports = operation is not None
    i64 = b"\x7e"
    types = [b"\x60\x01" + i64 + b"\x01" + i64, b"\x60\x02" + i64 + i64 + b"\x01" + i64]
    imported = text("bone") + text(operation or "") + b"\x00\x01"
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
                   + number(1) + text(parameter) + number(0)
                   + number(1) + number(11) + text(capability) + text(capability) + number(0)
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

    def module_by_hand(self, capability, parameter, operation):
        """Without the operation the module runs; with it, it does not."""
        with open(os.path.join(self.directory, "by_hand.wasm"), "wb") as handle:
            handle.write(by_hand(capability, parameter, operation))
        if operation is None:
            self.bone_says("a module written by hand", ["run", "by_hand.wasm"], 7)
        else:
            self.bone_says("a module written by hand that imports the operation", ["run", "by_hand.wasm"], 1,
                           errors=UNKNOWN_IMPORT % operation)

    def refused_entry(self, name):
        """The program checks, and neither command starts its entry point."""
        self.bone_says(name, ["check", name], 0, output=None)
        self.bone_says(name, ["build", name, "-o", name + ".wasm"], 1, errors="the host supplies only the capabilities")
        self.bone_says(name, ["run", name], 1, errors=UNSUPPLIED)
        if os.path.exists(os.path.join(self.directory, name + ".wasm")):
            self.failures += 1
            print(f"{name}: bone build wrote a module", file=sys.stderr)


def check_capability(checks, capability):
    """Each row of the table for the capability."""
    name = capability.name
    checks.program("unnamed_" + name, capability.takes)
    checks.bone_says("the name alone", ["check", "unnamed_" + name], 1, errors="error[BONE-TYPE-009]")
    checks.program("built_" + name, f"{capability.uses}\nfunction make() -> capability {name} {{ return {name} {{}} }}\n",
                   depends=True)
    checks.bone_says("an interface built", ["check", "built_" + name], 1, errors="error[BONE-TYPE-015]")

    checks.program("copied_" + name, COPY + capability.takes)
    checks.refused_entry("copied_" + name)
    checks.program("imported_" + name, capability.uses + capability.takes, depends=True)
    checks.refused_entry("imported_" + name)
    checks.program("implemented_" + name, capability.uses + capability.implements, depends=True)
    checks.bone_says("the interface implemented in Bone", ["run", "implemented_" + name], 0, capability.printed)

    # The hidden mode builds the module, and `bone run` stops before any of
    # its code runs.
    checks.bone_says("the hidden mode",
                     ["run", checks.module, "--dir=source=.", "--dir=prelude=.", "--dir=out=out", "--",
                      "--build-embedded", "copied_" + name], 0, output=None)
    checks.bone_says("a module of the hidden mode", ["run", f"out/copied_{name}.wasm"], 1,
                     errors=UNKNOWN_IMPORT % capability.operation)
    checks.module_by_hand(name, capability.parameter, None)
    checks.module_by_hand(name, capability.parameter, capability.operation)

    # The manifest of compiler/ keeps the capability to the modules that need
    # it, and digest is none of them.
    path = os.path.join(checks.directory, "compiler", "digest.bone")
    with open(path, encoding="utf-8") as handle:
        source = handle.read()
    with open(path, "w", encoding="utf-8") as handle:
        handle.write(source.replace("\n\n", f"\n\nuse host.{name}\n", 1)
                     + f"\nfunction taking(given: borrow capability {name}) -> () effects {{ pure }} {{ return () }}\n")
    checks.bone_says("a module the manifest does not name", ["check", "compiler"], 1,
                     errors="error[BONE-BOUNDARY-001]")
    with open(path, "w", encoding="utf-8") as handle:
        handle.write(source)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    parser.add_argument("--bone", required=True)
    parser.add_argument("--module", required=True)
    parser.add_argument("--embedded", required=True)
    options = parser.parse_args()
    with tempfile.TemporaryDirectory() as directory:
        checks = Checks(os.path.abspath(options.bone), os.path.abspath(options.module), directory)

        os.mkdir(os.path.join(directory, "out"))
        shutil.copy(os.path.join(ROOT, "prelude", "prelude.bone"), directory)
        shutil.copytree(os.path.join(ROOT, "compiler"), os.path.join(directory, "compiler"))
        for capability in CAPABILITIES:
            check_capability(checks, capability)
        checks.bone_says("the embedded module itself",
                         ["run", os.path.abspath(options.embedded), "--dir=source=.", "--dir=prelude=.",
                          "--dir=out=out", "--", "--check", "copied_PackagePaths"], 1, errors="unknown import: `bone::")
        # What ProbeModules.load mints is no root, but a module can import its
        # operation all the same.
        checks.module_by_hand("ProbeModules", "probe_modules", "ProbeModule.call")
    return 1 if checks.failures else 0


if __name__ == "__main__":
    sys.exit(main())
