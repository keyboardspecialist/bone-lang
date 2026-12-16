"""The program description the Bone compiler in compiler/ encodes against
the C compiler's.

`bone build` records the description of the program it builds in the
custom section `bone` of the module it writes (src/program_description.c);
`compiler --description` prints, after a unit's IR, the description it
encodes from its own IR, in hexadecimal. The two must agree byte for byte,
except for the size of the entry's frame, which only the C compiler's back
end knows: it is read as 0 on both sides.
"""

import os
import subprocess
import tempfile


def number(data, at):
    """The unsigned LEB128 number at offset at, and the offset after it."""
    value = 0
    shift = 0
    while True:
        byte = data[at]
        at += 1
        value |= (byte & 0x7F) << shift
        shift += 7
        if not byte & 0x80:
            return value, at


def custom_section(module, name=b"bone"):
    """The payload of the last custom section named name in a Wasm module,
    or None."""
    found = None
    at = 8
    while at < len(module):
        identifier = module[at]
        size, at = number(module, at + 1)
        end = at + size
        if identifier == 0:
            length, start = number(module, at)
            if module[start:start + length] == name:
                found = module[start + length:end]
        at = end
    return found


def masked(payload):
    """A description with the size of its entry's frame written as 0: the
    version, the program, the entry, its offset and its result come before
    it."""
    at = number(payload, 0)[1]
    for _ in range(2):
        length, at = number(payload, at)
        at += length
    for _ in range(2):
        at = number(payload, at)[1]
    end = number(payload, at)[1]
    return payload[:at] + b"\x00" + payload[end:]


def in_c(bone, root, unit):
    """The description `bone build` records for unit below root, masked, or
    None when it builds no module."""
    with tempfile.TemporaryDirectory(prefix="bone-description-") as directory:
        module = os.path.join(directory, "module.wasm")
        done = subprocess.run([bone, "build", unit, "-o", module], capture_output=True, cwd=root)
        if done.returncode != 0:
            return None
        with open(module, "rb") as file:
            payload = custom_section(file.read())
    return None if payload is None else masked(payload)


def in_bone(sections):
    """The description the Bone compiler encoded in a unit's sections, or
    None."""
    if sections is None or "description" not in sections:
        return None
    return bytes.fromhex("".join(sections["description"]))


def first_difference(expected, got):
    at = next((index for index, (left, right) in enumerate(zip(expected, got)) if left != right),
              min(len(expected), len(got)))
    return (f"{len(expected)} bytes in C, {len(got)} in Bone, first different at {at}: "
            f"C {expected[at:at + 24].hex()}, Bone {got[at:at + 24].hex()}")


def compare(label, kind, units, bone, c):
    """Compares the descriptions of units: bone maps each unit to the
    sections the Bone compiler printed, c each to what the C compiler made
    of it, whose "description" is its description or None. Prints the
    counts; returns the failures and the counts."""
    failures = []
    built = 0
    alike = 0
    for unit in units:
        expected = c[unit].get("description")
        if expected is None:
            continue
        built += 1
        got = in_bone(bone.get(unit))
        if got is None:
            failures.append(f"{label} {kind} {unit}: the Bone compiler encoded no description")
        elif got != expected:
            failures.append(f"{label} {kind} {unit}: {first_difference(expected, got)}")
        else:
            alike += 1
    print(f"{label} {kind}: descriptions alike {alike}/{built}")
    return failures, {"built": built, "alike": alike}
