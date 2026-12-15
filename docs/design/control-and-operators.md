# Design: binding `is`, bare `return`, bit operations, small helpers, test reports

Status: draft for the owner's approval, 2026-12-15. No compiler code lands
before the rules in section 3 are approved. Codes proposed here
(`BONE-PARSE-034`) were free at commit 1470a6ab; check again when the work
lands, since other designs are in flight.


> **Owner's decisions, 2026-12-15.** All six recommendations in §4 are accepted.

## 1. Summary

- **Binding `is`.** `e is pattern` may bind names. The names are visible in
  the conjuncts to the right of it in an `&&` chain, in the then-block of an
  `if`, in the body of a `while`, and in the value of a `match` or `recover`
  arm whose guard binds them. There is no `if let`. An `is` that binds under
  `||` or `!`, or inside another operator, is `BONE-PARSE-034`. With
  `let … else` this covers both cases: continue when it matches (`is`) and
  leave when it does not (`let … else`).
- **Bare `return`.** In a function whose result type is `()`, `return` means
  `return ()`. The value of `return` starts on the same line.
- **Bit operations** are prelude intrinsics, not operators: `bit_and`,
  `bit_or`, `bit_xor`, `bit_not`, `shift_left`, `shift_right` (arithmetic)
  and `shift_right_logical`. They work on the 64-bit two's complement
  pattern, never overflow, and require a shift amount from 0 to 63.
- **Small helpers** in the prelude, written in Bone: `min`, `max`, `abs`,
  `clamp`, and for text `pad_start` and `ascii_upper`. Together with
  `to_text_base`, these spell padded and uppercase digits, so
  `to_text_base` itself is unchanged.
- **List patterns**: not now. They go in the Later table.
- **One `ensures` block** stays. `BONE-PARSE-008` gets a message that says
  how to write several conditions. **`bone test` explains a false test**: it
  names the first false conjunct of the test's final expression and, for a
  comparison, gives both operands. This is tooling. The language does not
  change.

**What the self-hosted compiler and the tools need.**

- *Parser.* A Bone parser looks ahead in a token list all the time:
  `match get(tokens, at) { some(token) => …, none => … }`. JSON's `read.bone`
  works around the missing binding test with `byte_at(input, i)` returning
  `-1` as a sentinel. With binding `is`, that becomes
  `if get(tokens, at) is some(comma()) && … {`, and a parser can loop with
  `while get(tokens, at) is some(token) && token.kind != eof {`.
- *Leaving early.* `write.bone` writes `return ()` twice to leave a `()`
  function early. `let … else { return () }` appears in tests. A
  checker that walks a tree has dozens of these.
- *Wasm binary writer.* `i32.const` and `i64.const` immediates are *signed*
  LEB128. Encoding a negative value needs a floor division by 128, which
  `/` does not give, since `/` truncates toward zero. Decoding a signed
  LEB128 value needs sign extension. Little-endian `i64` data segments need
  logical shifts and masks. UTF-16 surrogates (JSON `\u` escapes) can be
  done with `*` and `/` today, as `read.bone` does. Bit operations make
  that code read as the RFC reads, but it is not what forces them.
- *Diagnostics and dumps.* `to_lower_hex4` in `value.bone` pads with
  `slice("000", 0, 4 - byte_length(digits))`. A disassembler prints
  `0x00FF`, and a code-point dump prints `U+00E9`. The front end compares its
  positions with `min` and `max` and clamps columns.
- *Tests.* The JSON tests chain ten comparisons with `&&`, and a failure
  says only `evaluated to false`.

## 2. The design

### 2.1 Binding `is`: why not `if let`

`is` already takes a pattern, with the same top-level rule as a `match` arm
(a bare name is a variant), and it already appears in `if` and `while`
conditions and in contracts. Its only restriction today is "binds no names"
(`BONE-PARSE-016`). Lifting that restriction where the names are sure to be
bound adds no new syntax and no second way to test a pattern, and
no existing program changes meaning. `if let p = e` would follow
`let … else`'s top-level rule (a bare name binds). It would need `while let`
and Rust-style let-chains for the `&&` case, and it would leave two
spellings of "does `e` match `p`". The names a test binds are visible only
where the test is known to have been true. That place is decided by syntax:
the conjuncts after it, the then-block, the loop body, the arm value. So
no flow analysis is needed, and there is no "smart cast" after an `if`.

**Run time.** An `&&` chain that contains a binding test is evaluated as
steps: each conjunct in turn, and for a test, match and bind. The first
false step ends the chain. Both back ends lower the chain to one IR node:
`BONE_IR_EXPRESSION_CONDITION`, a list of steps that are either a Boolean
expression or a value, a pattern and the bindings of the test. `if`,
`while` and arm guards hold such a node, and elsewhere it is a `Bool`
value. The bindings are those of `match` arms, with the same reference
counting in WebAssembly. They are released at the end of their scope on the
matched path. On the other path nothing was bound.

### 2.2 Bit operations: functions, not operators

`|` is now the separator of alternatives. After `is`, `x is 1 | 2` must keep
meaning a pattern. `&` sits next to `&&`. `>>` would be lexed as one token
inside `List<List<Int64>>`, unless the lexer splits it again. C's
precedence (`a & b == c`) is a known trap. Operators would make 6 tokens, 3
precedence levels, formatter rules and fuzz surface, for code that a few
functions in a writer use. Prelude intrinsics cost one table entry each, and
each maps to one Wasm instruction (`i64.and`, `i64.or`, `i64.xor`, `i64.shl`,
`i64.shr_s`, `i64.shr_u`). They read clearly in review:
`bit_or(bit_and(value, 0x7F), 0x80)`. If the Wasm writer shows that the
calls are dense enough to hurt, operators can be added later without
changing the functions' meaning.

**Overflow and range.** `+ - * /` are checked arithmetic. Bit operations act
on the 64-bit pattern, so they have no overflow: `shift_left(1, 63)` is the
least `Int64`, and `shift_left(0x7F, 60)` drops the high bits. A LEB128
decoder relies on this at its tenth byte. The shift amount must be 0 to
63, by `requires`. Wasm takes the amount modulo 64, C leaves it undefined,
and JavaScript takes it modulo 32. A contract gives one answer in every back
end and catches the bug where it is made. `shift_right` fills with the sign
bit, so it is floor division by 2^n, the operation signed LEB128 needs.
`shift_right_logical` fills with zeros, for byte extraction.

### 2.3 Test reports

A test receives no capabilities and reads no input, so running it again
gives the same result. When a test is false, `bone test` evaluates it once
more in the interpreter, recording the conjuncts of its final expression.
It does this even after `--wasm`, which also cross-checks the back ends.
It then prints the first false one, with operand values in the literal
syntax diagnostics already use (`@entry`). Wasm needs no value printer, and
no `Show` trait is needed. An `expect a == b` statement would change the
language to fix a report. It would also add a second way to fail a test and
a runtime code, and Wasm would need to render values of any type.

### 2.4 One `ensures` block

The spec says each clause appears "at most once" (`@functions`, Appendix A),
and the parser reports `BONE-PARSE-008 duplicate function clause`. A block
already holds any number of conditions, one per line. A violation names the
condition, not the block, so a second block adds nothing that one block
does not have. It would add a second spelling of the same contract, an
order question between blocks, and more for `bone contracts` and
`bone diff` to align. The friction was the message, which says what is
wrong but not what to write.

## 3. Proposed specification text

### 3.1 Pattern matching (@patterns): replace the *Variant tests* paragraph

````typst
*Variant tests.* `e is pattern` is a `Bool`: true when the value of `e` matches the pattern, which is written as at the top of a `match` arm, so a bare name is a variant. `e` is evaluated once, the pattern is checked against its type as in a `match`, and it works on everything `match` can scrutinize: `shape is circle(_)`, `command is "add"`, `flag is some(true)`. A pattern that matches every value makes a test that always holds, which is `BONE-MATCH-001`; bind with `let`. `is` binds like `==`, so `!(shape is empty)` needs its parentheses and `a is p && b is q` does not. Where a `{` would begin a block --- the condition of an `if` or `while`, a `match` value --- a record pattern after `is` is parenthesized, as a record literal is: `if (order is Order { status = pending() }) { … }`. Variant tests are pure and may appear in contracts.

*Binding tests.* The pattern of a test may bind names, `get(tokens, at) is some(token)`, when the test is a _conjunct_ of an expression that is not itself the operand of an operator. An expression is a conjunct of itself, and the operands of `&&` and the inside of parentheses that are conjuncts are conjuncts. A test that binds names anywhere else --- under `!` or `||`, as the operand of a comparison or of arithmetic, beside `with` or `.` --- is `BONE-PARSE-034`: its names could be unbound where they are read. The names are immutable bindings, visible:

- in the conjuncts to the right of the test, in the same expression;
- when the expression is the condition of an `if`, in the block that follows it (not in `else`, and not after the `if`);
- when it is the condition of a `while`, in the loop body (not in `invariant` or `decreases`), bound afresh on each pass;
- when it is the guard of a `match` or `recover` arm, in the arm's value.

The conjuncts are evaluated from left to right, and the first that is false or does not match makes the expression false; the names of a test are bound only when its pattern matches, and only then are the conjuncts after it evaluated. Two tests of one expression MUST NOT bind the same name (`BONE-RESOLVE-003`). In a contract, `old(…)` cannot mention a name a test binds (`BONE-CONTRACT-003`). To leave when a value does not match, use `let … else` (@destructuring).

#listing([Binding tests in `if`, `while` and a precondition.], ```bone
module cursor

public enum Token {
    number(value: Int64),
    plus,
}

function leading(tokens: List<Token>) -> Int64 effects { pure } {
    if get(tokens, 0) is some(number(value)) && value > 0 {
        return value
    }
    return 0
}

function total(tokens: List<Token>) -> Int64 effects { pure } {
    var at = 0
    var sum = 0
    while get(tokens, at) is some(number(value)) decreases { length(tokens) - at } {
        sum += value
        at += 1
    }
    return sum
}

function first(tokens: List<Token>) -> Int64
effects { pure }
requires { get(tokens, 0) is some(number(value)) && value >= 0 }
{
    return leading(tokens)
}

test "binding tests" {
    let tokens = [Token.number(2), Token.number(3), Token.plus]
    leading(tokens) == 2 && total(tokens) == 5 && total([]) == 0 && first(tokens) == 2
}
```)

Decided with the owner on <date>.
````

In Appendix A's Notes, replace "The pattern after `is` binds no names" with
"The pattern after `is` binds names only as a conjunct (@patterns)".

### 3.2 Functions (@functions) and the expressions table

Replace "A function whose result type is `()` may omit `return`; …" with:

````typst
A function whose result type is `()` may omit `return`, and in it a bare `return` means `return ()`; in any other function, and in a lambda whose result type is not `()`, a bare `return` is `BONE-TYPE-004`. The value of `return` begins on the line of `return`, so a `return` at the end of a line, or before `}`, is bare. Otherwise the body's last expression or a `return` gives the result.
````

Table row: `([`return e`, `return`], [Ends the function with a result; bare in a function that returns `()`.]),`
Grammar: `| "return" expression?`, and in Notes: "The expression after `return`
begins on the same line."

### 3.3 Bit operations and integer helpers (new paragraph after the operators paragraph of @expressions, and in the prelude listing)

````typst
*Integers.* Besides the operators, the prelude has these functions on `Int64`. The bit operations act on the 64-bit two's complement pattern of their operands and never overflow; they are intrinsics, one machine operation each in both back ends.

#spec-table(
  (1.3fr, 2.4fr),
  ([Function], [Result]),
  (
    ([`bit_and`, `bit_or`, `bit_xor` \ `(a, b) -> Int64`], [The bits set in both, in either, in exactly one of `a` and `b`. `bit_and(x, 0xFF)` is the low byte of `x`, for every `x`.]),
    ([`bit_not(value) -> Int64`], [Every bit inverted: `-value - 1`.]),
    ([`shift_left(value, amount) -> Int64`], [The bits moved `amount` places toward the most significant, zeros entering; bits moved past the 64th are lost, so `shift_left(1, 63)` is the least `Int64`. Requires `0 <= amount <= 63`.]),
    ([`shift_right(value, amount) -> Int64`], [The bits moved `amount` places toward the least significant, copies of the sign bit entering: the floor of `value / 2^amount`, so `shift_right(-1, 7)` is `-1`. Requires `0 <= amount <= 63`.]),
    ([`shift_right_logical(value, amount) -> Int64`], [The same with zeros entering, so the result of a negative `value` is non-negative when `amount > 0`. Requires `0 <= amount <= 63`.]),
    ([`min`, `max` \ `(a, b) -> Int64`], [The smaller and the larger of `a` and `b`.]),
    ([`abs(value) -> Int64`], [`value` without its sign. `abs` of the least `Int64` stops with `BONE-RUNTIME-INTEGER-OVERFLOW`, as its negation does.]),
    ([`clamp(value, low, high) -> Int64`], [`value` limited to `low .. high` inclusive. Requires `low <= high`.]),
  ),
)

A shift amount outside `0 .. 64` is a precondition violation at the call, in every back end. Decided with the owner on <date>.
````

Prelude listing additions (the intrinsic names follow `int.to_text`):

````bone
/// The bits set in both a and b.
@intrinsic("int.bit_and")
public function bit_and(a: Int64, b: Int64) -> Int64
effects { pure }

// bit_or ("int.bit_or"), bit_xor ("int.bit_xor") and bit_not ("int.bit_not",
// one parameter `value`) are declared the same way.

/// value's bits moved amount places up, zeros entering; bits past the 64th
/// are lost.
@intrinsic("int.shift_left")
public function shift_left(value: Int64, amount: Int64) -> Int64
effects { pure }
requires { amount >= 0 && amount <= 63 }

// shift_right ("int.shift_right") and shift_right_logical
// ("int.shift_right_logical") are declared the same way.

/// The smaller of a and b.
public function min(a: Int64, b: Int64) -> Int64
effects { pure }
ensures { result <= a && result <= b && (result == a || result == b) }
{
    if a <= b { return a }
    return b
}

// max is min with >= and the conclusion reversed.

/// value without its sign; the least Int64 overflows, as -value does.
public function abs(value: Int64) -> Int64
effects { pure }
ensures { result >= 0 }
{
    if value < 0 { return -value }
    return value
}

/// value limited to low .. high, both included.
public function clamp(value: Int64, low: Int64, high: Int64) -> Int64
effects { pure }
requires { low <= high }
ensures { result >= low && result <= high }
{
    return min(max(value, low), high)
}

/// text preceded by copies of fill, so that it is width characters long;
/// text itself when it is already that long.
public function pad_start(text: Text, width: Int64, fill: Text) -> Text
effects { pure }
requires { length(fill) == 1 }
ensures { length(result) == max(width, length(text)) }
{
    var padded = ""
    for _ in length(text) .. width {
        padded += fill
    }
    return padded + text
}

/// text with the letters a to z replaced by A to Z, every other character
/// unchanged.
public function ascii_upper(text: Text) -> Text
effects { pure }
ensures { byte_length(result) == byte_length(text) }
{
    let bytes = to_bytes(text)
    var upper: Bytes = []
    for index in 0 .. length(bytes) {
        let byte = bytes[index]
        upper += [if byte is 0x61 .. 0x7B { byte - 0x20 } else { byte }]
    }
    match to_text(upper) {
        some(converted) => { return converted }
        none => { unreachable }
    }
}
````

Rows for the text table in @text:

````typst
    ([`pad_start(text, width, fill) -> Text`], [`text` preceded by copies of the one character `fill` up to `width` characters; `text` when it is that long already. `pad_start(to_text_base(233, 16), 4, "0")` is `"00e9"`. Requires `length(fill) == 1`.]),
    ([`ascii_upper(text) -> Text`], [`text` with `a`–`z` replaced by `A`–`Z`; other characters, including other letters, unchanged. `ascii_upper(to_text_base(255, 16))` is `"FF"`.]),
````

In @prelude, add "the integer functions (@expressions)" to the list of what
the prelude declares.

### 3.4 Contracts and tests

Add to @contracts, after the first paragraph:

````typst
A declaration has at most one `requires` and one `ensures` block (`BONE-PARSE-008`). A block holds any number of conditions, one per line, which are checked in the order written, and a violation names the condition that was false. One block per clause gives `bone contracts` and `bone diff` one place to read each kind of condition.
````

Replace the last sentences of @tests from "`bone test` runs every test" on:

````typst
`bone test` runs every test in a package: `true` passes; `false`, a runtime error, a violated contract or an unhandled failure fails. When a test is false, `bone test` says which part: it evaluates the test again in the interpreter, which gives the same result since a test receives no capabilities, and reports the first false conjunct (@patterns) of the test's final expression --- the expression itself, or a block's last expression, taken again when that is a block --- with its location. When that conjunct is a comparison (`==`, `!=`, `<`, `<=`, `>`, `>=`), the report also gives the values of both operands, written as in diagnostics (@entry). If the second evaluation is not false, as when a WebAssembly run met a limit the interpreter does not, the report says so instead. The report never changes a result. A test has no row to declare errors in, so it may `fail` with, and let propagate, any error type. Tests receive no capabilities.
````

The text report reads:

```text
FAIL "formats" (examples/json/tests.bone): 157:9 is false: format(value) == expected
  left:  "[\n  1\n]\n"
  right: "[1]\n"
```

With `--diagnostic-format=json`, a `false` test gains
`"conjunct": {"offset": N, "line": L, "column": C, "operator": "==",
"left": "…", "right": "…"}` (the last three only for a comparison). This is an
additive field in `bone.test-results` version 1.

### 3.5 Diagnostics, Later, Changes

````typst
    ([`BONE-PARSE-034`], [A pattern after `is` that binds names where the test is not a conjunct: under `!` or `||`, or the operand of another operator.]),
    ([`BONE-PARSE-016`], [No longer: a pattern after `is` that binds names.]),
    ([`BONE-TYPE-004`], [Also: a bare `return` in a function whose result type is not `()`.]),
````

The message of `BONE-PARSE-008` for a second `requires` or `ensures` becomes
`a function has one ensures clause; write each condition on its own line in it`.

Later table:

````typst
    ([List patterns], [`[]`, `[x]`, `[first, ..rest]` in `match`. Indexing, `get` and `let … else` cover fixed positions, and a `..rest` binding would copy the rest of the list at every match; waits on a program that is clearly shorter with them and a list view that does not copy.]),
````

Changes since v0.3, Added: "Binding tests `e is some(x)` in conditions, `&&`
chains and guards; bare `return`; the integer functions `bit_and`, `bit_or`,
`bit_xor`, `bit_not`, `shift_left`, `shift_right`, `shift_right_logical`,
`min`, `max`, `abs`, `clamp`; `pad_start` and `ascii_upper`; `bone test`
names the false part of a test." Status rows as implemented.

## 4. Decisions for the owner

1. **How does a condition bind a pattern's names?** Recommendation: binding
   `is` (section 2.1). The names are visible in later conjuncts, the
   then-block, the `while` body and a guarded arm's value. Elsewhere it is
   `BONE-PARSE-034`. Alternatives: `if let p = e { … }` and `while let`,
   with Rust's let-chains for `&&`. This is a second spelling of the test,
   and its top-level rule (a bare name binds) differs from `is`. Or keep
   status quo: `match` and `let … else` only.
2. **Bit operations: operators or prelude functions?** Recommendation:
   seven prelude intrinsics, `bit_and`, `bit_or`, `bit_xor`, `bit_not`,
   `shift_left`, `shift_right`, `shift_right_logical`. They add no tokens and
   no precedence levels, and they do not clash with `|` in patterns or with
   `>>` in nested generics. Alternatives: the operators `& ^ ~ << >>` with
   `|`, which needs `|` resolved by context and `>>` split in type arguments;
   or nothing, and write LEB128 with `/`, `%` and a hand-written floor
   division.
3. **Shift and overflow rules.** Recommendation: amounts 0 to 63 by
   `requires`. All seven never overflow, since they act on the bit pattern,
   so `shift_left` drops bits. `shift_right` is arithmetic (floor division by
   2^n), and `shift_right_logical` fills with zeros. Alternatives:
   `shift_left` checked like `*` (an overflow error when bits are lost,
   which a LEB128 decoder must then mask around); amounts of 64 and over
   defined as 0 or -1; or the amount taken modulo 64, as in Wasm.
4. **The small additions as one group: bare `return`, `min`, `max`, `abs`,
   `clamp`, `pad_start`, `ascii_upper`, and `to_text_base` unchanged?**
   Recommendation: yes. Bare `return` is accepted only where the result is
   `()`, and `return ()` stays valid. Alternatives: extend `to_text_base`
   with width and case parameters (`to_text_base(v, 16, 4, true)`, Boolean
   arguments that read badly), or a `to_hex(value, width)`. Or leave the
   helpers to each program, as `to_lower_hex4` does today. Or make bare
   `return` the only spelling and reject `return ()`. That would be a
   special case, since `()` is an expression.
5. **List patterns now?** Recommendation: no. Add them to the Later table.
   The front end indexes a token list and never takes a head and tail. A
   `..rest` binding copies the list at each match, and list values do not
   share slices. Alternatives: fixed-length patterns only (`[]`, `[a, b]`),
   about 250 lines in the exhaustiveness checker for little use; or the
   full form with a copying `..rest`.
6. **Several `ensures` blocks, and asserting in tests.** Recommendation:
   keep one block per clause, with a better `BONE-PARSE-008` message. Make
   `bone test` name the first false conjunct and the operands of a false
   comparison by evaluating again in the interpreter (tooling, no language
   change). Alternatives: allow repeated `ensures` blocks, concatenated in
   order; or an `expect a == b` statement in tests, with its own runtime code
   and a value renderer in WebAssembly; or both.

## 5. Implementation sketch

| Commit | Area | Change | Lines |
| --- | --- | --- | --- |
| 1 | `src/parser.c`, `src/typecheck.c`, spec | Bare `return`: no value when the next token is on a new line or is `}`; the checker types it as `()` (`BONE-TYPE-004` otherwise). New `BONE-PARSE-008` message. Also replace `return ()` in `examples/json/write.bone` and the prelude. | 40 |
| 2 | `src/prelude.bone`, spec | `min`, `max`, `abs`, `clamp`, `pad_start`, `ascii_upper` in Bone. `to_lower_hex4` in `examples/json` becomes `pad_start(…)`. | 90 |
| 3 | `src/intrinsic.c`, `src/interpreter.c`, `src/wasm_emit_body.c`, prelude, spec | Seven intrinsics. The interpreter shifts on `uint64_t` (no signed-shift UB). Wasm emits `i64.and/or/xor`, `i64.xor` with -1, `i64.shl`, `i64.shr_s`, `i64.shr_u`. `requires` is checked by the ordinary contract path. | 130 |
| 4 | `src/parser.c`, `src/hir.c`, `src/typecheck.c`, `src/effectcheck.c`, `src/ownership.c`, `src/contract.c`, `include/bone/ir.h`, `src/ir.c`, `src/interpreter.c`, `src/wasm_emit_body.c`, `src/formatter.c`, spec | Binding `is`. The parser keeps a binding test as `BONE_EXPR_IS` (pattern and value) instead of desugaring it to `match`, and checks the conjunct position (`BONE-PARSE-034`). Resolution opens a scope per chain that extends into the then-block, loop body or arm value. Typing types the pattern against the value. The IR has `BONE_IR_EXPRESSION_CONDITION` (steps: a `Bool` expression, or value + pattern + bindings) used by `if`, `while`, guards, and as a `Bool` value elsewhere. The interpreter evaluates the steps in order. Wasm emits a block per chain whose misses branch to the else path, with bindings set by `lower_pattern` and released at scope end like arm bindings. Non-binding `is` keeps its current lowering. | 650 |
| 5 | `src/main.c`, `src/interpreter.c`, `src/wasm_cli.c`, `docs/`, spec | Test reports. On a false test, run it again in the interpreter with `explain` set on the request. The interpreter records the span, and for comparisons the operand values, of each conjunct of the test's final expression as it evaluates it. The CLI prints the last one recorded with the existing value printer. Add the JSON field. | 220 |

The total is about 1,130 lines of compiler code and 600 lines of tests.
Each commit is green on the fast suite in the default, Wasm and ASan builds,
and can be reverted on its own. Commit 4 is the only one that touches IR
and memory reclamation. Its hard parts are the scope that crosses from an
expression into a block (resolution must close it after the then-block, not
after the condition), and making sure the Wasm `else` path never releases a
binding that was not set. Commit 1 changes a parse. No program in the
corpus or the examples has a `return` at the end of a line, but the commit
must check that again.

## 6. Tests

**Program corpus (`tests/programs/`, interpreter and Wasm):**
- `is_binding`: `if … is some(x) && x > 0`; nested `some(number(v))`; two
  tests in one chain; a record pattern in parentheses; `while get(xs, i) is
  some(x)` with `decreases`; a guard `some(n) if n is positive(p) => p`; a
  `requires` with a binding test, met and violated; a binding chain as a
  `let` value and as a call argument; a list bound in the then-block and
  appended to there (checks reclamation in Wasm); a lambda created in the
  then-block capturing the bound name.
- `is_binding_rejected` (CLI diagnostics): binding under `!`, under `||`,
  in `(x is some(n)) == true`, and as `f(x is some(n)) && n > 0` with `n`
  read outside the argument (`BONE-PARSE-034`, `BONE-RESOLVE-002`). Also the
  name read in `else` and after the `if` (`BONE-RESOLVE-002`), the same name
  twice in a chain (`BONE-RESOLVE-003`), an irrefutable `pair is (a, b)`
  (`BONE-MATCH-001`), and `old(n)` in `ensures` (`BONE-CONTRACT-003`).
- `return_bare`: early `return` in a `()` function, in a match arm, in a
  `let … else` block, in a `()` lambda, and `return` at the end of a line
  followed by a statement. `return_bare_rejected`: bare `return` in an
  `Int64` function (`BONE-TYPE-004`).
- `bit_operations`: and, or, xor and not on negative values and the least
  `Int64`; shifts by 0 and 63; `shift_right(-1, 63)` is -1;
  `shift_right_logical(-1, 63)` is 1; a signed and an unsigned LEB128
  encoder and decoder that round-trip 0, ±1, ±63, ±64, 624485, -123456 and
  the `Int64` extremes, with bytes compared to the Wasm spec's examples;
  surrogate pairs combined and split. `bit_operations_contract`:
  `shift_left(1, 64)` and `shift_right(1, -1)` give
  `BONE-RUNTIME-REQUIRE-VIOLATION` in both back ends.
- `prelude_int_helpers`: `min`, `max`, `clamp` at the bounds; `abs` of the
  least `Int64` gives `BONE-RUNTIME-INTEGER-OVERFLOW`; a module's own
  `clamp` still shadows the prelude's. `text_pad_upper`: `pad_start` with a
  longer text, a multibyte fill, width 0; `ascii_upper` leaves `é` alone.
- `test_reports` (CLI, text and JSON, with and without `--wasm`): a false
  `==` between texts and between records, `<` between integers, a false
  `is`, a false non-comparison conjunct, a final expression inside nested
  blocks, and a test that fails by a runtime error (unchanged report).

**C unit tests:** `tests/frontend_tests.c` for the AST of a binding test,
the conjunct positions that are accepted and rejected, and `return` before
a newline and before `}`. `tests/formatter_tests.c` for idempotence on both
forms.

## 7. What it does not do

- No `if let`, `while let` or `guard let`; no names bound into `else`, after
  an `if`, or into a loop's `invariant` or `decreases`; no flow-sensitive
  narrowing of a variable's type.
- No bit or shift operators and no new tokens; no wrapping arithmetic
  (`wrapping_mul` for hashes), unsigned types, rotations, population count
  or leading zeros. Each waits on a program that needs it.
- No `min` and `max` on `Text` or lists; no full Unicode case mapping; no
  width or case parameters on `to_text_base`.
- No list patterns.
- No repeated `requires` or `ensures` blocks; no `expect` or `assert`
  statement; no operand values in contract-violation reports at run time
  (the same recorder could serve them later).
- No change to the module interface, `host/bone.mjs`, or the run-time
  representation.
