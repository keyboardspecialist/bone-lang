#!/usr/bin/env python3
"""Runs functions of tests/probes/fixture on given inputs in modules of
probes (docs/wasm-backend.md, Modules of probes), with the hidden command
`bone --probe`.

    probes.py --bone build/bone --module build/bootstrap/b.wasm

--module is compiler/ built as a program, which has the hidden mode
--build-probes, but cannot run a probe.
"""

import argparse
import os
import random
import re
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
FIXTURE = "tests/probes/fixture"
LEAST = -(2**63)
GREATEST = 2**63 - 1

# What the functions of values.bone are given, and give back: each a value as
# diagnostics write it.
VALUES = {
    "integer": ["0", "-1", str(GREATEST), str(LEAST)],
    "boolean": ["true", "false"],
    "text": ['""', '"a b"', r'"\"\\\n\r\t\u{0}\u{1B}\u{7F}"', '"é€\U0001f600́"', '"' + "long " * 5000 + '"'],
    "unit": ["()"],
    "tuple": ['(1, (true, "x"))'],
    "raw": ["[]", "[0x00]", "[0x00, 0x7f, 0x80, 0xff]"],
    "mixed": [
        'Mixed { flag = true, nothing = (), pair = (-3, "p"), lines = [Line { sku = "a", quantity = 1 }, '
        'Line { sku = "b", quantity = 2 }], raw = [0x61], counts = ["one": 1, "two": 2], '
        'maybe = Option.some(Line { sku = "", quantity = 0 }), empty = Empty {} }',
        'Mixed { flag = false, nothing = (), pair = (0, ""), lines = [], raw = [], counts = [:], '
        "maybe = Option.none, empty = Empty {} }",
    ],
    "shape": ["Shape.point", "Shape.circle(-1)", 'Shape.named("s", [Shape.point, Shape.box(1, 2), Shape.named("", [])])'],
    "tree": ["Tree { value = 1, children = [Tree { value = 2, children = [] }, "
             "Tree { value = 3, children = [Tree { value = 4, children = [] }] }] }"],
    "chain": ["Chain.end", "Chain.link(1, Chain.link(2, Chain.end))"],
    "table": ["Table { rows = [2: Table { rows = [:] }, 1: Table { rows = [2: Table { rows = [:] }] }] }"],
    "lines": ["[:]", '[Line { sku = "a", quantity = 2 }: [1], Line { sku = "a", quantity = 1 }: []]'],
    "priced": ['Priced { price = Price(1000), short = Short("éé"), order = Order(Line { sku = "a", quantity = 1 }), '
               'many = NonEmpty([Price(0)]), boxed = Boxed(Option.some(Id(-1))), label = Label("l") }'],
    "pairs": ['Pair { first = "a", second = Pair { first = 1, second = Option.some(true) } }'],
    "non_empty": ['NonEmpty(["a"])'],
    "wide": ["Wide { " + ", ".join(f"{letter}{digit} = {ord(letter) * digit}" for letter in "abcdefg"
                                   for digit in range(5 if letter == "g" else 10)) + " }"],
    # The deepest values the call depth allows to read, and to check.
    "nested": ["N.s(" * 9999 + "N.z" + ")" * 9999],
    "nested_refined": ["R.s(" * 9999 + "R.z" + ", P(1))" * 9999],
}


class Generated:
    """Random values of the types of values.bone, as diagnostics write them."""

    def __init__(self, seed):
        self.random = random.Random(seed)

    def integer(self):
        return str(self.random.choice([self.random.randint(-9, 9), self.random.randint(LEAST, GREATEST)]))

    def text(self):
        named = {'"': '\\"', "\\": "\\\\", "\n": "\\n", "\r": "\\r", "\t": "\\t"}
        out = ""
        for _ in range(self.random.randint(0, 6)):
            byte = chr(self.random.choice([self.random.randint(0, 0x7F), self.random.randint(0x80, 0xD7FF),
                                           self.random.randint(0xE000, 0x10FFFF), ord('"'), ord("\\")]))
            out += named.get(byte) or (f"\\u{{{ord(byte):X}}}" if ord(byte) < 32 or ord(byte) == 127 else byte)
        return f'"{out}"'

    def items(self, item, most=4):
        return ", ".join(item() for _ in range(self.random.randint(0, most)))

    def line(self):
        return f"Line {{ sku = {self.text()}, quantity = {self.integer()} }}"

    def lines(self):
        keys = {self.line(): f"[{self.items(self.integer)}]" for _ in range(self.random.randint(0, 9))}
        return f"[{', '.join(f'{key}: {value}' for key, value in keys.items()) or ':'}]"

    def shape(self, depth=4):
        kind = self.random.randrange(4 if depth else 3)
        if kind == 3:
            return f"Shape.named({self.text()}, [{self.items(lambda: self.shape(depth - 1), 3)}])"
        return ["Shape.point", f"Shape.circle({self.integer()})", f"Shape.box({self.integer()}, {self.integer()})"][kind]

    def raw(self):
        return f"[{self.items(lambda: f'0x{self.random.randrange(256):02x}', 9)}]"


# Inputs that give another text back than they are, and what a function does
# with them; the messages of a stop are looked for from their start.
OUTCOMES = [
    # White space, hexadecimal numbers, fields in any order, every escape.
    ("values::raw", " value\t=\n[ 1 ,0x02, 0xfF ] ", "returned [0x01, 0x02, 0xff]"),
    ("values::integer", "value = 0x7fffffffffffffff", f"returned {GREATEST}"),
    ("values::integer", "value = -0x8000000000000000", f"returned {LEAST}"),
    ("values::line", 'value = Line{quantity=1,sku="a"}', 'returned Line { sku = "a", quantity = 1 }'),
    ("values::text", r'value = "\u{e9}\u{10FFFF}\'"', 'returned "é\U0010ffff\'"'),
    # Parameters in order; a type parameter stands for Int64.
    ("values::find_row", "value = [" + ", ".join(f'"k{n}": {n}' for n in range(300)) + '], key = "k277"',
     "returned Option.some(277)"),
    ("values::generic", "value = [3, 4]", "returned Option.some(3)"),
    ("values::generic", "value = []", "returned Option.none"),
    # inout parameters: what they hold after the call, unless it failed.
    ("endings::fill", "row = [1], by = 2, total = 3", "returned true; row = [1, 2]; total = 5"),
    ("endings::fill_failing", "row = [], by = 2", "returned (); row = [2]"),
    ("endings::fill_failing", "row = [], by = -2", 'failed with Missing { key = "-2" }'),
    # A capability implemented in Bone.
    ("endings::greet_quietly", 'value = "a"', 'returned "a"'),
    # The rows of 4.6 in docs/design/probes.md. Checking:
    ("endings::take_small", "value = Small(100), other = []",
     "not valid: 'value': the predicate of Small does not hold (code 20, "),
    ("endings::take_small", "value = Small(1), other = [Small(2), Small(100)]",
     "not valid: 'other': the predicate of Small does not hold (code 20, "),
    ("values::non_empty", "value = NonEmpty([])", "not valid: 'value': the predicate of NonEmpty does not hold (code 20, "),
    ("endings::take_doubled", f"value = Doubled({GREATEST})", "not valid: checked Int64 arithmetic overflow (code 7, "),
    # The function's own requires, and requires it breaks or that stops.
    ("endings::half", "value = 5", "refused: requires contract was not satisfied (code 18, call depth 1, "),
    ("endings::starts_at", 'value = "b", at = 0', "refused: requires contract was not satisfied (code 18, call depth 1, "),
    ("endings::quarter", "value = 6", "contract broken: requires contract was not satisfied (code 18, call depth 2, "),
    ("endings::checked_half", "value = 3", "contract broken: requires contract was not satisfied (code 18, call depth 2, "),
    ("endings::starts_at", 'value = "b", at = 9', "contract broken: requires contract was not satisfied (code 18, call depth 2, "),
    ("endings::doubled", f"value = {GREATEST}", "defect: checked Int64 arithmetic overflow (code 7, call depth 1, "),
    # Contracts.
    ("endings::wrong", "value = 7", "contract broken: ensures contract was not satisfied (code 19, "),
    ("endings::small", "value = 100", "contract broken: refined type predicate was not satisfied (code 20, "),
    ("endings::look", 'key = "b"', "contract broken: fails contract was not satisfied"),
    ("endings::invariant_", "count = 5", "contract broken: loop invariant was not satisfied (code 26, "),
    ("endings::measure", "count = 2", "contract broken: decreases measure did not get smaller (code 27, "),
    # An error the contract allows.
    ("endings::look", 'key = "a"', 'failed with Missing { key = "a" }'),
    ("endings::look", 'key = "z"', "returned 26"),
    # Defects.
    ("endings::add", f"left = {GREATEST}, right = 1", "defect: checked Int64 arithmetic overflow (code 7, "),
    ("endings::divide", "left = 1, right = 0", "defect: integer division by zero (code 8, "),
    ("endings::stop", 'message = "why"', "defect: why (code 15, "),
    ("endings::nowhere_", "value = 0", "defect: execution reached an unreachable statement (code 16, "),
    ("endings::item", "values = [1], at = 1", "defect: index 1 is out of range for a list of length 1 (code 24, "),
    ("endings::entry", 'values = [:], key = "k"', "defect: the map has no entry for this key (code 25, "),
    ("endings::byte", "value = 256", "defect: 256 is not a byte (0 to 255) (code 28, "),
    # Limits, in each phase that has a type or function to reach one.
    ("values::nested", "value = " + "N.s(" * 10000 + "N.z" + ")" * 10000, "did not finish reading: call depth limit exceeded"),
    ("endings::deep", "value = 0", "did not finish running: call depth limit exceeded"),
    ("endings::long", "value = 0", "did not finish running: step limit exceeded"),
    ("endings::large", 'value = "abc"', "did not finish running: step limit exceeded"),
    ("endings::wide_result", 'value = "' + "x" * 50 + '"', "did not finish rendering: "),
    # Refined types: the first of the values that holds.
    ("endings::Small", "[Small(100), Small(99), Small(1)]", "1"),
    ("endings::Small", "[Small(100), Small(101)]", "2"),
    ("endings::Small", "[]", "0"),
    ("endings::Tenth", "[Tenth(80), Tenth(0), Tenth(1)]", "not valid: integer division by zero (code 8, "),
    # Functions that cannot be run.
    ("endings::meter", "", "not run (takes a capability)"),
    ("endings::start", "", "not run (takes a capability)"),
    ("endings::callback", "", "not run (takes a function)"),
    ("endings::shown", "", "not run (takes a type parameter with a trait bound)"),
]

# Texts that are no input, and why: the message and the offset.
MALFORMED = [
    ("values::integer", "", "expected value at offset 0"),
    ("values::integer", "values = 1", "expected value at offset 0"),
    ("values::integer", "value 3", "expected '=' at offset 6"),
    ("values::integer", "value = ", "expected an Int64 at offset 8"),
    ("values::integer", "value = +1", "expected an Int64 at offset 8"),
    ("values::integer", "value = -", "expected an Int64 at offset 8"),
    ("values::integer", "value = 0x", "expected an Int64 at offset 8"),
    ("values::integer", f"value = {GREATEST + 1}", "the number is out of the range of Int64 at offset 8"),
    ("values::integer", f"value = {LEAST - 1}", "the number is out of the range of Int64 at offset 8"),
    ("values::integer", "value = 0x8000000000000000", "the number is out of the range of Int64 at offset 8"),
    ("values::integer", "value = " + "9" * 40, "the number is out of the range of Int64 at offset 8"),
    ("values::integer", "value = 1 2", "expected the end of the input at offset 10"),
    ("values::integer", "value = 1, value = 1", "expected the end of the input at offset 9"),
    ("values::find_row", "value = [:]", "expected ',' at offset 11"),
    ("values::find_row", 'key = "a", value = [:]', "expected value at offset 0"),
    ("values::boolean", "value = truest", "expected true or false at offset 8"),
    ("values::unit", "value = (1)", "expected ')' at offset 9"),
    ("values::tuple", "value = (1)", "expected ',' at offset 10"),
    ("values::tuple", 'value = (1, (true, "")', "expected ')' at offset 22"),
    ("values::raw", "value = [256]", "expected a byte, 0 to 255 at offset 9"),
    ("values::raw", "value = [-1]", "expected a byte, 0 to 255 at offset 9"),
    ("values::raw", "value = [1,]", "expected an Int64 at offset 11"),
    ("values::raw", "value = [1", "expected ']' at offset 10"),
    ("values::raw", "value = [1 2]", "expected ']' at offset 11"),
    ("values::text", "value = a", "expected a quoted text at offset 8"),
    ("values::text", 'value = "" x', "expected the end of the input at offset 11"),
] + [("values::text", 'value = "' + text, "no closing quote for the text at offset 8") for text in ("", "a", "\\", '\\"')] + [
    ("values::text", 'value = "' + text + '"', "no escape of a text literal at offset 9")
    for text in ("\\q", "\\u", "\\u{", "\\u{}", "\\u{12", "\\u{1234567}", "\\u{D800}", "\\u{110000}")
] + [
    ("values::line", "value = Lines { }", "expected Line at offset 8"),
    ("values::line", 'value = Line ( sku = "a" )', "expected '{' at offset 13"),
    ("values::line", "value = Line { }", "the field 'sku' is missing at offset 16"),
    ("values::line", 'value = Line { sku = "a" }', "the field 'quantity' is missing at offset 26"),
    ("values::line", 'value = Line { sku = "a", sku = "b" }', "the field 'sku' is given more than once at offset 29"),
    ("values::line", 'value = Line { sku = "a", quantity = 1, }', "expected a field of Line at offset 40"),
    ("values::line", 'value = Line { sku = "a", other = 1 }', "expected a field of Line at offset 26"),
    ("values::line", 'value = Line { sku = "a" quantity = 1 }', "expected ',' at offset 25"),
    ("values::line", 'value = Line { sku = "a"', "expected ',' at offset 24"),
    ("values::shape", "value = Shape", "expected '.' at offset 13"),
    ("values::shape", "value = Shape.square", "expected a variant of Shape at offset 14"),
    ("values::shape", "value = Shape.circle", "expected '(' at offset 20"),
    ("values::shape", "value = Shape.box(1)", "expected ',' at offset 19"),
    ("values::shape", "value = Shape.point()", "expected the end of the input at offset 19"),
    ("values::lines", "value = []", "expected Line at offset 9"),
    ("values::lines", 'value = [Line { sku = "a", quantity = 1 }: [], Line { quantity = 1, sku = "a" }: []]',
     "the key is repeated at offset 47"),
    ("values::priced", "value = Priced { price = 3 }", "expected Price at offset 25"),
    ("endings::Small", "Small(1)", "expected '[' at offset 0"),
    ("endings::Small", "[1]", "expected Small at offset 1"),
]

# The calls the tests of recordings.bone make to each of its functions, in
# order; `value = ` stands before a value alone. A function not named is not
# checked. Three of the tests do not finish.
UNFINISHED = 3
RECORDED = {
    "direct": [r'value = 1, name = "a\nb"', 'value = 2, name = ""'],
    "indirect": ["point = Point { x = 1, y = 3 }", "point = Point { x = 2, y = 0 }"],
    # The first 40 distinct ones, of two tests together.
    "many": list(range(40)),
    # The 401st call of a function is not looked at, the 400th is.
    "often": [1],
    "almost_too_often": [1, 2],
    # Tests that are false, that stop, that fail and that recover.
    "before_false": [1, 2],
    "before_stop": [2, 0],
    "before_failure": [1, 13],
    "recovered": [1, 2],
    # Tests that reach a limit: steps, memory, call depth.
    "before_steps": [1, 2],
    "before_memory": ['"abcdefgh"'],
    "endless": list(range(40)),
    "at_the_bottom": ['document = Document { source = "b" }, value = 1'],
    "descending": [3, 2, 1, 0],
    # A call is recorded before its requires is checked, and so are the calls
    # its clauses and predicates make.
    "refusing": [5, -5],
    "in_requires": [0],
    "in_ensures": [5],
    "is_even": [4],
    "push": ["row = [7], by = 1, total = 0", "row = [7, 1], by = 2, total = 1"],
    # Not kept: calls of generic functions, and those that pass a function or
    # a capability. The calls these make are.
    "generic_callee": [],
    "through_generic": [1],
    "applying": [],
    "as_value": [1],
    "in_lambda": [8],
    "metering": [],
    "counted": [3],
    "measured": [8],
    "nothing": [""],
    "never_called": [],
    # 64 KiB of arguments, and not a byte more.
    "long_text": ['"' + "a" * 65526 + '"', '"after"'],
    "long_field": ['Document { source = "' + "a" * 65504 + '" }', 'Document { source = "after" }'],
    "long_bytes": ["[" + ", ".join(["0x00"] * 10921) + "]", "[0x01]"],
}


def leb(module, at):
    """The LEB128 number at `at`, and where it ends."""
    value = shift = 0
    while True:
        byte = module[at]
        at += 1
        value |= (byte & 0x7F) << shift
        shift += 7
        if byte < 0x80:
            return value, at


def imports(module):
    """The names of a module's imports, which are all functions."""
    at = 8
    names = []
    while at < len(module):
        identity = module[at]
        size, at = leb(module, at + 1)
        if identity == 2:
            count, item = leb(module, at)
            for _ in range(count):
                words = []
                for _ in range(2):
                    length, item = leb(module, item)
                    words.append(module[item:item + length].decode())
                    item += length
                _, item = leb(module, item + 1)
                names.append(".".join(words))
        at += size
    return names


class Checks:
    def __init__(self, bone):
        self.bone = bone
        self.failures = 0

    def fail(self, message):
        self.failures += 1
        print(message if len(message) < 2000 else message[:2000] + "...", file=sys.stderr)

    def probe(self, calls, count=None):
        """The outcomes of calls, targets and inputs, all from one module: one
        for each, unless count says how many."""
        count = len(calls) if count is None else count
        return self.lines(FIXTURE, calls, count)

    def lines(self, package, calls, count=None):
        """The lines that calls print, count of them unless it is None."""
        arguments = [self.bone, "--probe", package] + [part for call in calls for part in call]
        done = subprocess.run(arguments, cwd=ROOT, capture_output=True)
        outcomes = done.stdout.decode().split("\n")[:-1]
        if done.returncode != 0 or done.stderr or count not in (None, len(outcomes)):
            self.fail(f"bone --probe exited with {done.returncode}, printed {len(outcomes)} lines for "
                      f"{len(calls)} calls and said {done.stderr.decode()!r}")
            return None
        return outcomes

    def recorded(self, package, functions, unfinished):
        """The calls the package's tests make to each function."""
        lines = self.lines(package, [("--recorded", function) for function in functions])
        found = {}
        for function in functions if lines else []:
            count, rest = lines.pop(0).split(" ", 1)
            if rest != f"calls, {unfinished} tests did not finish":
                self.fail(f"--recorded {function}: {count} {rest}")
            found[function] = [lines.pop(0) for _ in range(int(count))]
        return found


def expected_outcomes(seed):
    """Every call, and the start of its outcome, the whole of it when it
    returns."""
    calls = [(f"values::{name}", f"value = {value}", f"returned {value}") for name, values in VALUES.items()
             for value in values]
    generated = Generated(seed)
    for name in ("text", "lines", "shape", "raw"):
        for _ in range(100):
            value = getattr(generated, name)()
            calls.append((f"values::{name}", f"value = {value}", f"returned {value}"))
    calls += OUTCOMES
    calls += [(target, given, f"impossible reading: {reason} (code 1, ") for target, given, reason in MALFORMED]
    return calls


def check_recordings(checks):
    """The calls tests make, and that each can be made again as recorded."""
    found = checks.recorded(FIXTURE, [f"recordings::{name}" for name in RECORDED], UNFINISHED)
    for name, expected in RECORDED.items():
        inputs = found.get(f"recordings::{name}")
        expected = [call if isinstance(call, str) and (not call or re.match(r"\w+ = ", call)) else f"value = {call}"
                    for call in expected]
        if inputs != expected:
            checks.fail(f"the calls recorded of {name}: {inputs}, expected {expected}")
    calls = [(function, given) for function, inputs in found.items() for given in inputs]
    for (function, given), outcome in zip(calls, checks.probe(calls) or []):
        if outcome.startswith(("impossible", "not ", "did not finish reading")):
            checks.fail(f"{function} on {given!r}, as recorded: {outcome!r}")


def check_recorded_types(checks, seed):
    """Every type of values.bone: a test calls each of its functions with a
    value, and the text recorded is that value's and gives it back."""
    generated = Generated(seed)
    values = {name: list(values) for name, values in VALUES.items()}
    # A source may not nest as deeply as an input.
    values["nested"] = ["N.s(N.s(N.z))"]
    values["nested_refined"] = ["R.s(R.s(R.z, P(2)), P(1))"]
    for name in ("text", "lines", "shape", "raw"):
        values[name] = list(dict.fromkeys(values[name] + [getattr(generated, name)() for _ in range(20)]))
    with tempfile.TemporaryDirectory() as directory:
        with open(os.path.join(ROOT, FIXTURE, "values.bone"), encoding="utf-8") as handle:
            source = handle.read()
        for name, given in values.items():
            for at, value in enumerate(given):
                # A source writes the type arguments of such types.
                for written, typed in (("NonEmpty([P", "NonEmpty<Price>([P"), ("NonEmpty(", "NonEmpty<Text>("),
                                       ("Boxed(", "Boxed<Id>(")):
                    value = value.replace(written, typed)
                source += f'\ntest "{name} {at}" {{\n    let _ = {name}({value})\n    true\n}}\n'
        with open(os.path.join(directory, "values.bone"), "w", encoding="utf-8") as handle:
            handle.write(source)
        found = checks.recorded(directory, [f"values::{name}" for name in values], 0)
        if not found:
            return
        for name, given in values.items():
            if found.get(f"values::{name}") != [f"value = {value}" for value in given]:
                checks.fail(f"the calls recorded of {name}: {found.get(f'values::{name}')!r}, expected {given!r}")
        calls = [(function, given) for function, inputs in found.items() for given in inputs]
        for (function, given), outcome in zip(calls, checks.lines(directory, calls, len(calls)) or []):
            if outcome != given.replace("value =", "returned", 1):
                checks.fail(f"{function} on {given!r}, as recorded: {outcome!r}")


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    parser.add_argument("--bone", required=True)
    parser.add_argument("--module", required=True)
    parser.add_argument("--seed", type=int, default=random.randrange(2**32), help="of the generated values")
    options = parser.parse_args()
    checks = Checks(os.path.abspath(options.bone))

    calls = expected_outcomes(options.seed)
    given = [call[:2] for call in calls]
    outcomes = checks.probe(given)
    for (target, value, expected), outcome in zip(calls, outcomes or []):
        whole = not expected.endswith(("(code 1, ", ", ", ": ", "satisfied"))
        if outcome != expected if whole else not outcome.startswith(expected):
            checks.fail(f"{target} on {value!r}\n  expected {expected!r}\n  got      {outcome!r}")
    # The same calls in another order, so that each comes after others: no
    # call may see what an earlier one did, even one a limit stopped.
    order = list(range(len(calls)))
    random.Random(options.seed).shuffle(order)
    again = checks.probe([given[index] for index in order])
    for index, outcome in zip(order, again or []):
        if outcomes and outcome != outcomes[index]:
            checks.fail(f"{given[index]}: {outcome!r} after other calls, {outcomes[index]!r} before")

    # Each limit alone, and a call with more room before and after one with
    # less: none may find what the other left.
    row = 'value = "' + "x" * 50 + '"'
    limited = [
        ("5000, 100000, 10, 1048576", "values::integer", "value = 1", "returned 1"),
        ("5000, 100000, 10, 1048576", "endings::long", "value = 0", "did not finish running: step limit exceeded"),
        ("5000, 100000, 10, 1048576", "endings::deep", "value = 0", "did not finish running: call depth limit exceeded"),
        ("5000, 100, 10, 1048576", "values::text", row, "did not finish reading: step limit exceeded"),
        ("10000000, 200000000, 10, 1048576", "endings::wide_result", row, "did not finish rendering: memory limit exceeded"),
        ("10000000, 9000000000, 10, 268435456", "endings::wide_result", 'value = "x"', "returned [[\"x\", "),
        ("10000000, 200000000, 10, 1048576", "endings::wide_result", row, "did not finish rendering: memory limit exceeded"),
        ("9000000000, 100000, 10, 67108864", "endings::large", 'value = "abc"', "did not finish running: memory limit exceeded"),
        ("9000000000, 100000, 10, 100", "endings::large", 'value = "a"', "did not finish running: memory limit exceeded"),
        ("5000, 100000, 1, 1048576", "endings::quarter", "value = 6", "did not finish running: call depth limit exceeded"),
    ]
    calls = [call for limits, target, given, _ in limited for call in (("--limits", limits), (target, given))]
    for (limits, target, _, expected), outcome in zip(limited, checks.probe(calls, len(limited)) or []):
        if not outcome.startswith(expected):
            checks.fail(f"{target} under {limits}: {outcome!r}, expected {expected!r}")

    check_recordings(checks)
    check_recorded_types(checks, options.seed)

    # The compiler as a program builds the module, which has only the imports
    # of a module of probes, though the fixture's entry point takes a Console.
    # But it runs none.
    with tempfile.TemporaryDirectory() as directory:
        compiler = [checks.bone, "run", os.path.abspath(options.module), "--dir=source=.", "--dir=prelude=prelude",
                    f"--dir=out={directory}", "--"]
        built = subprocess.run(compiler + ["--build-probes", FIXTURE], cwd=ROOT, capture_output=True, text=True)
        path = os.path.join(directory, "tests_probes_fixture.wasm")
        if built.returncode != 0 or not os.path.exists(path):
            checks.fail(f"--build-probes: {built.returncode}, {built.stdout!r}, {built.stderr!r}")
        else:
            with open(path, "rb") as handle:
                names = imports(handle.read())
            if sorted(names) != ["bone.bone:argument", "bone.bone:phase"]:
                checks.fail(f"a module of probes imports {names}")
            if "\ta recursive function\n" not in built.stdout or "\tgreet_quietly\n" not in built.stdout or "\tgreet\n" in built.stdout or "\tSmall\n" not in built.stdout:
                checks.fail(f"--build-probes lists {built.stdout!r}")
        # The module `bone test` runs records nothing.
        built = subprocess.run(compiler + ["--build-tests", FIXTURE], cwd=ROOT, capture_output=True, text=True)
        with open(path, "rb") as handle:
            if built.returncode != 0 or b"bone_probe_text" in handle.read():
                checks.fail(f"--build-tests: {built.returncode}, {built.stdout!r}, {built.stderr!r}")
        refused = subprocess.run(compiler + ["--probe", FIXTURE, "/" + FIXTURE, "values::integer", "value = 1"],
                                 cwd=ROOT, capture_output=True, text=True)
        if "only the compiler in bone can run probes" not in refused.stdout:
            checks.fail(f"--probe in the compiler as a program: {refused.stdout!r}, {refused.stderr!r}")
    if checks.failures:
        print(f"{checks.failures} failures; generated values: --seed {options.seed}", file=sys.stderr)
    return 1 if checks.failures else 0


if __name__ == "__main__":
    sys.exit(main())
