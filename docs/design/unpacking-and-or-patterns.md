# Design: destructuring, or-patterns and range patterns

Status: draft for the owner's approval, 2026-12-14. No compiler code lands
before the rules in section 2 are approved.

## 1. Summary

- `let` takes a tuple or record pattern: `let (q, r) = divide(17, 5)`, nested, with `_`. The pattern must be irrefutable (`BONE-MATCH-004`).
- `let pattern = e else { … }` takes a refutable pattern; the block must leave, like `require … else`.
- `for` and quantifier headers take an irrefutable pattern. The source's type decides what it is matched against: a list element, or a map entry as `(key, value)`. `for (k, v) in m` keeps its meaning.
- Or-patterns `p | q` work in `match`, `is` and `recover`, at the top of an arm or nested. Every alternative binds the same names with the same types (`BONE-MATCH-003`). Exhaustiveness and reachability treat the alternatives as separate rows.
- `Int64` range patterns `low .. high` are half-open, like `..` in `for`, and take literal bounds only.

**What self-hosting and real tools need.** A front end written in Bone returns
pairs everywhere: `(node, next_position)`, `(value, rest)`, `(errors, tree)`.
Without destructuring, each call becomes a `let` plus `.0` and `.1`, or a
one-arm `match` that adds a level of indentation. Symbol tables and
diagnostics are lists of tuples, which `for (name, info) in table` reads
directly. Token and node classification is a long run of variants that share
one arm (`plus | minus => …`, `token is comma | right_paren`). A lexer
classifies code points by range (`48 .. 58`, `97 .. 123`) once a
code-point API exists (another feature group). `let … else` replaces the
`match get(xs, i) { some(x) => x, none => return … }` that appears in every
parser and tool that reads input. None of this changes the run-time model:
each construct lowers onto the pattern machinery that `match` and `for`
already use in both back ends.

## 2. Proposed specification text

The fragments below are written to be pasted into `docs/specification.typ` at
the places named.

### 2.1 Expressions and statements (table in @expressions)

Replace the first row with:

````typst
    ([`let x = e`, `let x: T = e`, `let (a, b) = e`, `let p = e else { … }`], [Immutable binding, or destructuring (@destructuring).]),
````

### 2.2 New subsection after @bindings

````typst
=== Destructuring <destructuring>

`let` may bind several names at once by giving a pattern in place of the name: `let (quotient, remainder) = divide(17, 5)`. The pattern is a tuple pattern or a record pattern, written as in a `match` arm (@patterns): its parts may be names, `_`, literals, variants, ranges, alternatives, and further tuple and record patterns, and a bare name inside it always binds. `let name = e` and `let _ = e` keep their meaning.

- The pattern MUST be irrefutable: it matches every value of its type, which means a `match` with this pattern as its only arm would be exhaustive. A tuple or record pattern whose parts are names and `_` is irrefutable. A literal, a range, or a variant of an enum that has more than one variant is not (`BONE-MATCH-004`, whose message points to `let … else` and `match`).
- In `let (a, b): (Int64, Text) = e` the type is the type of the whole value, and the pattern is checked against it.
- `e` is evaluated once. Then the parts are bound from left to right as written. The names are immutable bindings for the rest of the block, as with `let`. Two names in one pattern MUST differ (`BONE-RESOLVE-003`).
- Every name binds data (`BONE-TYPE-028`, as in every pattern). A position that holds a capability or a bound operation is written `_`. A destructuring `let` uses the value of `e` the way `let x = e` does. So when `e` is a local that holds a capability, the whole local is moved, and the capability in the `_` position is not bound to anything (@value-semantics). To read the data parts of such a local without moving it, read them by field or element: `let n = pair.1`.
- `var` declares exactly one name. `var (a, b) = e` is `BONE-PARSE-032`: destructure with `let` and copy into a `var`. A tuple of places is not a place, so `(a, b) = (b, a)` is `BONE-TYPE-025`. Parameters are names (@functions).

*`let … else`.* `let pattern = e else { … }` accepts any pattern, including a refutable one. When the value matches, the names are bound as above. When it does not match, the block runs, and the block MUST NOT complete normally: like the block of `require … else` (@defects), it ends with `return`, `fail`, `panic`, `break` or `continue` (`BONE-TYPE-002`). The names are not visible in the block. If the pattern always matches, the block is unreachable (`BONE-MATCH-001`). At the top of the pattern a bare name binds, so a payloadless variant is written `empty()`.

Matching counts toward the interpreter's step limit in the same way as matching a `match` arm.

#listing([Destructuring with `let`, and `let … else`.], ```bone
module spans

record Span {
    start: Int64,
    end: Int64,
}

function divide(a: Int64, b: Int64) -> (Int64, Int64)
effects { pure }
requires { b != 0 }
{
    return (a / b, a % b)
}

function width(span: Span) -> Int64 effects { pure } {
    let Span { start, end } = span
    return end - start
}

function first_width(spans: List<Span>) -> Int64 effects { pure } {
    let some(Span { start, end = stop }) = get(spans, 0) else { return 0 }
    return stop - start
}

test "destructuring" {
    let (q, r) = divide(17, 5)
    let (_, (low, high)) = ("bounds", (q, r))
    let spans = [Span { start = 2, end = 7 }]
    low == 3 && high == 2 && width(spans[0]) == 5 && first_width(spans) == 5 && first_width([]) == 0
}
```)
````

### 2.3 `for` loops (@for)

Replace the three bullets and the paragraph that follows them ("A list or a
range is named by one name … `match` on `pair`.") with:

````typst
- `for pattern in xs { … }` visits the elements of a list in order.
- `for (key, value) in m { … }` visits the entries of a map in insertion order (@maps).
- `for i in a .. b { … }` visits the `Int64` values from `a` up to but not including `b`; it visits nothing when `a >= b`.

The header gives a pattern for each element: `_`, a name, or a tuple pattern in parentheses whose parts are any patterns (@patterns). The pattern MUST be irrefutable for the element's type (`BONE-MATCH-004`): a `for` loop does not skip elements, so filter with `if` or `match` in the body. The source's type decides what the pattern is matched against, never the shape of the header. For a list it is the element, for a range the `Int64`, and for a map the entry, which is matched as the pair `(key, value)`. A map is therefore named by a tuple pattern of two parts (`BONE-TYPE-037` otherwise), and a list of pairs by a pattern for one pair. `for (k, v) in m` names a map's keys and values. `for (name, count) in pairs` destructures each `(Text, Int64)` of a list. The parts may themselves be patterns: `for (key, (low, high)) in bounds` over a `Map<Text, (Int64, Int64)>`, and `for (index, Cell { row, column }) in cells` over a `List<(Int64, Cell)>`. A record pattern at the top of the header is not accepted (`BONE-PARSE-030`): write a name and destructure it with `let` in the body. Quantifiers (@quantifiers) take the same headers under the same rules. Any other source after `in` --- an integer, a text, a tuple, an `Option`, a function, a capability --- is `BONE-TYPE-037`; a malformed header is `BONE-PARSE-030`.
````

In "Why a `for` loop cannot run forever", replace "The loop variable is an
immutable binding" with "The names the header binds are immutable bindings".

### 2.4 Pattern matching (@patterns)

Add two items to the list of patterns:

````typst
- alternatives, `red | green`, which match what any one of them matches;
- an `Int64` range, `0 .. 10`, which matches the integers from the first literal up to but not including the second.
````

Add after the paragraph on literal patterns:

````typst
*Alternatives.* `p | q` matches a value that `p` or `q` matches. It may stand wherever a pattern may, at the top of an arm or inside another pattern: `red | green => …`, `some(red() | green())`, `(0, _) | (_, 0)`. `|` separates alternatives up to the `,`, the closing bracket, the `if` of a guard or the `=>` around them, so `circle(r) | ring(r, _)` has two alternatives and `some(a | b, c)` has one pattern with alternatives followed by `c`. A line that begins with `|` continues the pattern before it. `||` is never a pattern (`BONE-PARSE-016`).

- The alternatives are tried from left to right. The first one that matches binds the names, and the alternatives after it are not tried.
- Every alternative MUST bind the same names, and each name MUST have the same type in every alternative (`BONE-MATCH-003`). After `is`, no alternative binds anything.
- At the top of an arm a bare name is a variant in every alternative (`empty | full => …`). Inside another pattern a bare name binds, so a nested payloadless variant is written `empty()`.
- A guard is evaluated once, after the first matching alternative has bound the names. If the guard is false, the arm does not apply and the next arm is tried; the later alternatives of the same arm are not.
- Exhaustiveness counts an arm with alternatives as one arm per alternative. An alternative is unreachable when every value it matches is already matched by an earlier arm without a guard or by an earlier alternative of the same pattern (`BONE-MATCH-001`). So is an arm all of whose alternatives are unreachable.
- In a `recover` arm every alternative MUST concern the same error type (`BONE-FAIL-007`). Bare type names, `name: Type` and `()` are not alternatives (`BONE-PARSE-016`). A `fails` line is one pattern without alternatives; write one line per alternative (`BONE-PARSE-016`).

*Ranges.* `low .. high`, where `low` and `high` are `Int64` literals and either may be negative, matches the `Int64` values from `low` up to but not including `high`, as `..` does in a `for` loop: `0 .. 10` matches the ten values 0 to 9. A range MUST have `low < high`; an empty range matches nothing and is `BONE-MATCH-001`. A bound that is not a literal is `BONE-PARSE-016`. A literal out of the range of `Int64` is `BONE-TYPE-029`. Like an integer literal, a range matches only a value of exactly `Int64` (`BONE-MATCH-001`). Ranges and literals may overlap, and the first arm that matches wins. An arm whose range is covered by earlier guardless literals and ranges in the same position, with nothing else to match, is unreachable (`BONE-MATCH-001`). An `Int64` position is exhaustive only with a `_` or a binding there, whatever ranges and literals cover (`BONE-MATCH-001`). In the header of a `for` loop or quantifier, `x is 0 .. 10` reads `0 .. 10` as the pattern; to compare a range with a source, write the comparison in the body.

Decided with the owner on <date>.
````

Add to the listing in @patterns (or as a second listing):

````typst
#listing([Alternatives and ranges.], ```bone
module tokens

public enum Token {
    plus,
    minus,
    star,
    number(value: Int64),
    name(text: Text),
}

public function precedence(token: Token) -> Int64 effects { pure } {
    return match token {
        plus | minus => 1
        star => 2
        number(_) | name(_) => 0
    }
}

public function digit_kind(code: Int64) -> Text effects { pure } {
    return match code {
        48 .. 58 => "digit"
        65 .. 91 | 97 .. 123 => "letter"
        _ => "other"
    }
}

test "alternatives and ranges" {
    let operator = Token.minus is plus | minus
    operator && precedence(Token.star) == 2 && digit_kind(55) == "digit" && digit_kind(122) == "letter"
}
```)
````

### 2.5 Grammar (Appendix A)

````typst
statement       := "let" let_pattern (":" type)? "=" expression ("else" block)?
                 | "var" NAME (":" type)? "=" expression
                 | …
let_pattern     := NAME | pattern                 (a bare NAME is the binding)
binder          := name_or_ | "(" pattern ("," pattern)+ ","? ")"
pattern         := alternative ("|" alternative)*
alternative     := "_" | "true" | "false" | "-"? INTEGER | TEXT | NAME
                 | "-"? INTEGER ".." "-"? INTEGER
                 | NAME "(" (pattern ("," pattern)* ","?)? ")"
                 | "(" pattern ("," pattern)+ ","? ")"
                 | NAME "{" (field_pattern ("," field_pattern)* ","?)? "}"
````

Add to the Notes: "A `|` that begins a line continues the pattern before it.
In a `for` or quantifier header, and after `is` there, `..` after an integer
literal belongs to the pattern."

### 2.6 Diagnostics (@diagnostics)

Add to the code table for texts, lists, maps, `for` and quantifiers, or to a
new pattern table:

````typst
    ([`BONE-MATCH-003`], [The alternatives of a pattern bind different names, or one name with different types.]),
    ([`BONE-MATCH-004`], [A pattern that can fail to match where only an irrefutable one is allowed: a `let` without `else`, the header of a `for` loop or a quantifier.]),
    ([`BONE-PARSE-032`], [A pattern after `var`.]),
    ([`BONE-PARSE-016`], [Also: a range bound that is not an `Int64` literal; `||` in a pattern; a type name or `name: Type` among alternatives in `recover`; alternatives in a `fails` line.]),
    ([`BONE-MATCH-001`], [Also: an empty range; an unreachable alternative; an `else` block after a pattern that always matches.]),
````

### 2.7 Other edits

- Remove the "Or-patterns and range patterns" row from the Later table.
- Add to "Changes since …, Added": "Destructuring `let`, `let … else`, patterns in `for` and quantifier headers, alternatives `p | q`, and `Int64` range patterns (@destructuring, @for, @patterns)."
- Status table rows: "Destructuring `let`; `let … else`" Implemented; "Patterns in `for` and quantifier headers" Implemented; "Or-patterns and `Int64` range patterns" Implemented.

### 2.8 Both back ends

Every construct lowers to the typed IR patterns that `match` already uses, so
the interpreter and WebAssembly run the same pattern tree. A destructuring
`let` evaluates its value once and then matches it. An irrefutable match
cannot fail. A refutable one either binds or runs the `else` block. The
alternatives of a pattern are tried left to right, with the same first-match
rule in both back ends. A range is two signed comparisons. Matching does not
allocate, so it has no memory effect in WebAssembly. Step charging follows the
existing rule: the interpreter charges one step for each pattern node it
examines (an alternatives node, each alternative tried, and each range), and
WebAssembly charges engine fuel. The spec already says the two stop at
different points.

## 3. Decisions for the owner

1. **How do `for (k, v) in m` and `for (x, y) in pairs` coexist?** Recommendation: the header is an irrefutable pattern and the source's type decides what it is matched against. A map entry is the pair `(key, value)`, so a map still needs a two-part tuple pattern (`BONE-TYPE-037`), and a list of pairs is destructured by the same spelling. Existing code keeps its meaning. Alternatives: a separate spelling for map entries (`for k: v in m`), which breaks existing programs; or no destructuring in headers (status quo), which keeps `for pair in pairs` plus a `let` in the body.
2. **Refutable patterns in `let`: add `let p = e else { … }`?** Recommendation: yes, in the last commit of the series so it can be dropped on its own. Its block follows the rule of `require … else` (it must leave), and it removes the most common one-arm `match` in parsers. Alternative: irrefutable `let` only, and use `match` for anything that can fail to match.
3. **With alternatives and a guard, which alternatives are tried?** Recommendation: the first alternative that matches binds, the guard runs once, and a false guard moves to the next arm. This is one pass and needs no backtracking in either back end. Alternative (Rust's rule): `p | q if g => e` means the two arms `p if g => e` and `q if g => e`, so a false guard retries with `q`. That differs only when both alternatives match the same value with different bindings.
4. **Range patterns: include now, and in which form?** Recommendation: include them now, for `Int64` only, as half-open `low .. high` with literal bounds, the same meaning `..` has in `for` and quantifiers. A lexer needs them for code points, and with the interval split in the exhaustiveness checker they cost about 200 lines. Alternatives: inclusive `low ..= high` (a new token, and a second meaning for ranges); or defer ranges until a code-point API exists.
5. **Where may destructuring appear?** Recommendation: only `let`, `let … else`, and `for`/quantifier headers. No `var (a, b)` (`BONE-PARSE-032`), no destructuring parameters (parameters are the names in contracts, named arguments, `old(p)` and the contract view), no assignment to a tuple of places, and no binding of capabilities: `BONE-TYPE-028` stays, and a capability's position is `_`, which moves the whole value. Alternatives: allow any of these. The one with real use is binding a capability part (`let (console, rest) = split(…)`), which needs authority provenance on pattern bindings and should be designed with the capability wrappers.

## 4. Implementation sketch

| Area | Files | Change | Lines |
| --- | --- | --- | --- |
| Lexer, formatter | `src/lexer.c`, `include/bone/token.h`, `src/formatter.c` | `BONE_TOKEN_PIPE` for a lone `\|`; spacing around `\|`; `..` already spaced | 30 |
| AST, parser | `include/bone/ast.h`, `src/parser.c` | `BONE_PATTERN_OR` (children = alternatives), `BONE_PATTERN_RANGE` (span of both literals); `let_statement` gains `pattern` and `else_block`; `let (`, `let Name {`, `let Name(` parse a pattern; `var` with a pattern is `BONE-PARSE-032`; `\|` loop in `bone_parser_pattern_depth`, a line may begin with `\|`; `..` after an integer literal | 250 |
| Resolution | `src/hir.c` | Bind pattern names of a `let` in the block scope after the value (and not in `else`). For alternatives, resolve each alternative's names to the locals of the first alternative: `syntax_locals[pattern]` of a later `x` maps to the first `x`'s local, with no `BONE-RESOLVE-003` across alternatives; report `BONE-MATCH-003` for differing name sets here | 140 |
| Types | `src/typecheck.c` | Type the `let` pattern against the value (or the annotation), then check irrefutability by running `bone_type_match_useful` with a wildcard candidate against the one row (`BONE-MATCH-004`, or `BONE-MATCH-001` for a useless `else`). Replace the header shape check at the `BONE-TYPE-037` site with "map needs a two-part tuple" plus irrefutability. Alternatives: type every alternative against the same type and compare binding types (`BONE-MATCH-003`). Usefulness: expand alternatives in matrix rows; a candidate with alternatives is checked one alternative at a time against the rows plus the earlier alternatives. Ranges: `Int64` constructors become intervals, and a candidate interval is split at the row bounds in its column. `recover`: alternatives must select one error type | 450 |
| Effects, ownership, contracts | `src/effectcheck.c`, `src/ownership.c`, `src/contract.c` | Walk the new `let` fields. The `else` block is a branch, like `require`'s fallback. The value is used `OWNED`, as a `match` scrutinee is. Quantifier-bound names now include nested names for the `old` check (`BONE-CONTRACT-003`) | 80 |
| IR | `include/bone/ir.h`, `src/ir.c`, `src/ir_writes.c` | `BONE_IR_PATTERN_OR` and `BONE_IR_PATTERN_RANGE` (`integer`, new `upper`). A `BINDING` pattern gets `slot`, its position in the arm's bindings, which are collected from the first alternative only. `BONE_IR_STATEMENT_LET` gains `pattern`, `bindings` and `else_block` (`local` stays `BONE_IR_NONE` for a pattern) | 150 |
| Interpreter | `src/interpreter.c` | `match_pattern` writes `leaves[slot]` instead of appending; `OR` tries children in order; `RANGE` compares. `LET` with a pattern evaluates, matches, then binds or runs `else` | 90 |
| Wasm | `src/wasm_emit_body.c` | `lower_pattern`: `RANGE` is two `br_if` to `miss`. `OR` is a block per alternative whose misses go to the next alternative, with the last missing to the outer `miss`. Bindings are set inside the alternative that matched (they go into `tests`, because each alternative binds from different subjects). `LET` with a pattern reuses `lower_pattern`, with `miss` going to the `else` block or to an unreachable trap | 130 |
| Docs | `docs/specification.typ`, `docs/feature-status.md`, PDF | Section 2 text | 150 |

**The hard parts.**
- **Usefulness with alternatives.** Nested alternatives (`(a | b, c | d)`) must expand inside `bone_type_match_specialize`: a row whose first cell is an alternatives node becomes one row per alternative before it is specialized. To report an unreachable alternative, the alternatives of a candidate are checked one at a time against the matrix extended with the earlier alternatives. The existing 8192-step budget (`BONE-MATCH-002`) bounds the blow-up.
- **Interval splitting for ranges.** Represent an `Int64` constructor as `[low, high)` (a literal is `[v, v+1)`, with care at `INT64_MAX`). When the candidate's first cell is an interval, split it at every row bound that falls inside it. The candidate is useful when some piece is useful in the matrix of rows whose interval contains that piece, plus wildcard rows. `Int64` stays incomplete, so a wildcard candidate keeps using the default matrix.
- **Slot-indexed bindings.** Alternatives can bind names in different orders (`pair(a, b) | swapped(b, a)`), so positional leaves stop being enough. Slots fix this in one place. Iteration and `recover` reuse the change.
- **The block scope of `let` names in IR cleanup.** Pattern locals of a `let` join the block's `cleanup` slice, as a `let` local does today.

**Commits, each green on the fast suite in the default and the Wasm build:**
1. Destructuring `let` (irrefutable), `BONE-MATCH-004`, `BONE-PARSE-032`, slot-indexed bindings; programs and spec 2.2 without `else`.
2. Patterns in `for` and quantifier headers; update `for_rejected`; spec 2.3.
3. Alternatives in `match`, `is` and `recover`, `BONE-MATCH-003`, formatter; remove from Later; spec 2.4 (alternatives).
4. `Int64` range patterns with interval splitting; spec 2.4 (ranges).
5. `let … else` (if decision 2 is approved); spec 2.2 `else` paragraph.

Total about 1,300 lines of compiler code and 700 lines of tests.

## 5. Tests

**Program corpus (`tests/programs/`, run by the interpreter and Wasm):**
- `let_destructure_tuple`: a function returning `(Int64, Text)`; nested `let (a, (b, _)) = …`; annotation `let (x, y): (Int64, Int64) = …`; a `List` and a `Map` inside the tuple; a value evaluated once (a counter in an `inout` call).
- `let_destructure_record`: `let Point { x, y = py } = p`; a record inside a tuple; a single-variant enum `let wrapped(v) = w`; a literal sub-pattern on a `()` field where allowed.
- `let_destructure_capability`: `let (_, n) = holder` with a record holding `Console`, then a use of `holder`, giving `BONE-OWNERSHIP-001`; `let n = holder.count` keeps `holder` usable.
- `let_destructure_rejected` (diagnostics through the CLI): `let some(x) = o` (`BONE-MATCH-004`), `var (a, b) = p` (`BONE-PARSE-032`), `let (c, n) = holder` binding `Console` (`BONE-TYPE-028`), `let (x, x) = p` (`BONE-RESOLVE-003`), arity mismatch (`BONE-MATCH-001`), the wrong record name (`BONE-MATCH-001`), `(a, b) = (b, a)` (`BONE-TYPE-025`).
- `let_else`: success and `else` paths with `return`, `fail` (recovered by the caller), `break` and `continue` inside a `for`; a name not visible in the block (`BONE-RESOLVE-002`); a block that completes (`BONE-TYPE-002`); `else` after an irrefutable pattern (`BONE-MATCH-001`).
- `for_tuple_patterns`: `for (name, count) in pairs`; `for (i, (a, b)) in …`; `for (k, (lo, hi)) in map`; `for (_, Cell { row, column }) in cells`; `sum (_, n) in pairs { n }`; `all (a, b) in pairs { a <= b }`; the existing `for_map_entries` unchanged.
- `for_rejected` updated: `pair_over_a_list` now reports `BONE-MATCH-001` (a tuple pattern needs a tuple). New: a refutable header `for (0, x) in pairs` (`BONE-MATCH-004`), `for some(x) in options` (`BONE-MATCH-004`), and a record pattern at the top of the header (`BONE-PARSE-030`).
- `or_patterns`: top-level variants; nested `some(red() | green())`; bindings `circle(r) | ring(r, _)`; alternatives with bindings in a different order; `is` with alternatives inside `&&`; `recover` with `frozen | overdrawn(_) => …`; an alternative continued on the next line with a leading `|`; guard semantics: `(x, _) | (_, x) if x > 5 => …` on `(1, 9)` falls through to the next arm (decision 3).
- `or_patterns_rejected`: different names (`BONE-MATCH-003`), the same name with different types (`BONE-MATCH-003`), an unreachable second alternative (`BONE-MATCH-001`), an unreachable nested alternative (`some(red() | red())`), non-exhaustive with alternatives (`BONE-MATCH-001`), `recover` alternatives across two error types (`BONE-FAIL-007`), `AccountError | Text =>` in `recover` (`BONE-PARSE-016`), `|` in a `fails` line (`BONE-PARSE-016`), `a || b` as a pattern (`BONE-PARSE-016`).
- `range_patterns`: classification with negative bounds (`-10 .. 0`); the bound excluded (`9` vs `10` at `0 .. 10`); `-9223372036854775808 .. 0`; ranges in a tuple position; `code is 48 .. 58`; a literal after an overlapping range that is still reachable (`0 .. 5` then `7`).
- `range_patterns_rejected`: an empty range `5 .. 5` (`BONE-MATCH-001`); a bound that is a name (`BONE-PARSE-016`); a range on `Text` and on a distinct type over `Int64` (`BONE-MATCH-001`); a range covered by earlier ranges (`0 .. 10`, `10 .. 20`, then `5 .. 15`; `BONE-MATCH-001`); an `Int64` match covered entirely by ranges and literals but without `_` (`BONE-MATCH-001`); an out-of-range bound (`BONE-TYPE-029`).

**C unit tests:**
- `tests/frontend_tests.c`: AST shape of `let (a, b) = e`, `let P { x } = e`, `let some(x) = e else { … }`, alternatives (one node, ordered children), ranges with negative bounds, a leading-line `|`; `BONE-PARSE-032` and the `BONE-PARSE-016` cases above.
- `tests/typecheck_tests.c`: `BONE-MATCH-003` and `BONE-MATCH-004` messages and spans; exhaustiveness with nested alternatives and ranges; the `BONE-MATCH-002` limit still reported for an exponential alternatives pattern.
- `tests/formatter_tests.c`: ` | ` and ` .. ` spacing in patterns; a line that starts with `|` is kept; idempotence.

## 6. What it does NOT do

- No destructuring parameters, no `var (a, b)`, and no assignment to a tuple of places (`(a, b) = (b, a)`). Swapping stays `let t = a` / `a = b` / `b = t`, or `swap(inout a, inout b)`.
- No binding of capabilities or bound operations through any pattern (`BONE-TYPE-028`). There are no partly moved values.
- No refutable `for` headers and no filtering loops: a `for` loop visits every element.
- No `for entry in m` binding a map entry as one tuple value; the entry is always named `(k, v)`.
- No record pattern at the top of a `for` or quantifier header.
- No ranges over `Text`, distinct or refined types, and no open-ended (`10 ..`) or inclusive ranges; no non-literal bounds.
- No alternatives in `fails` lines, and no type names among `recover` alternatives.
- No binding of a whole value alongside its parts (`name @ pattern`).
- No change to the run-time representation, the module interface or `host/bone.mjs`.
