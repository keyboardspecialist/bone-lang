# Design: newlines before `(` and `{`

Status: draft for the owner's approval, 2026-12-15. Nothing in `src/`,
`compiler/`, the tests or the specification changes before the decisions in
section 4 are approved. No new diagnostic code is proposed; one
(`BONE-PARSE-015`) is retired.

## 1. Summary

- **One rule for the three postfix brackets.** A newline ends an expression
  before `(`, `[` and `{`: the `(` of a call, the `[` of an index and the `{`
  of a record literal are on the line of what they follow, and a `(`, `[` or
  `{` that begins a line never continues the expression before it. This is
  already the rule for `[` (an index) and, in the parser, for `{` (a record
  literal); only `(` changes. It holds everywhere, inside brackets too, and
  in patterns (the `(` of a variant pattern, the `{` of a record pattern).
- **Effect.** `match (actual, wanted) { … }` can have a tuple pattern on
  every arm without commas; a block can end with a tuple; a `recover` arm
  `() =>` and a `fails` line that begins with `(` need no lookahead; a block
  statement may follow any statement, so `BONE-PARSE-015` goes.
- **Cost.** In the 1085 `.bone` files of the repository no expression
  continues a call across a line, so nothing that works today changes
  meaning. An experimental parser built with this rule passes the whole fast
  suite except the one unit test that asserts `BONE-PARSE-015`.
- **Code goes away.** Three lookaheads per parser (the `() =>` test, the
  fails-guard test before `(`, the fails-guard test in a pattern) and the
  `BONE-PARSE-015` check with its six call sites, in both `src/parser.c` and
  `compiler/`. Three sentences of the specification that say "needs the
  comma" become unnecessary.

## 2. Problem

**Tuples at the start of a line.** The specification says (Lexical rules)
"a `(` at the start of a line continues the previous expression as a call",
and repeats it for `match` arms ("a tuple pattern after an arm value on the
line above needs the comma") and `recover` arms. So:

```bone
return match (left, right) {
    (some(value), _) => Option.some(value)
    (none(), some(value)) => Option.some(value)     // read as a call of `Option.some(value)`
    (none(), none()) => Option.none
}
```

is `BONE-PARSE-016` today ("expected a match pattern; found =>"), and a
block cannot end with a tuple after a statement:

```bone
let y = x
(y, y)            // read as `x(y, y)`
```

It also happens after an `if` statement, since `if` is an expression and
takes postfix operators: `if y > 0 { y = 1 }` followed by `(y)` on the next
line is `BONE-TYPE-010` ("expression is not callable").

The parsers carry special cases to make the commonest arm shapes work
anyway: a line that begins `() =>` is the next `recover` arm, and in a
`fails` block a line that has a `when` is the next guard "even when it
begins with `(`". Every other shape needs a comma.

**Block statements after a name.** A `{` that begins a line is never a
record literal in either parser (the postfix loop already checks for a line
break before `{`). But after a statement whose expression ends in a name,
field or type application, the parser reports `BONE-PARSE-015` ("a record
literal's opening brace must be on the same line as its type") instead of
reading the block statement that is there:

```bone
total = subtotal
{                     // BONE-PARSE-015
    let tax = rate * total
    total += tax
}
```

After a call or a literal the same block is accepted (ten such block
statements are in `tests/`). The diagnostic was a hint for a record
literal whose `{` was moved to the next line; it now forbids valid code. On
the same line the `{` would be read as a record literal, but two statements
on one line are an error anyway, so only the next-line case matters.

## 3. Evidence

All counts are over the 1085 `.bone` files under `compiler/`, `examples/`,
`tests/` and `src/` at 0312bb1c, found with a token scanner (comments and
literals skipped) and then read by hand.

**Code that relies on `(` or `{` continuing across a line: none.**

| Token at the start of a line, after an expression-ending token | Sites | What it is |
| --- | --- | --- |
| `(` that continues a call | 0 | |
| `(` of a `recover` arm `() =>` after an arm value | 2 | relies on the `() =>` lookahead: `tests/programs/failure_recover_success_arm/main.bone:106`, `tests/programs/refined_fails_guards/main.bone:64` |
| `(` of a `fails` guard after a guard | 1 | relies on the `when` lookahead: `tests/programs/failure_guard_payload/main.bone:57` |
| `(` after a statement that takes no postfix (`let … else`, `while`) | 2 | already a new statement: `compiler/typecheck.bone:987`, `compiler/resolver.bone:246` |
| `{` that continues a record literal | 0 | impossible today |
| `{` block statement after a call or literal | 10 | accepted today, unchanged |
| `{` block statement after a name | 0 | `BONE-PARSE-015` today |

A `(` or `{` that begins a line after `,`, an opening bracket or an operator
(52 and 2 sites) does not follow an expression and is not affected.

**Code bent around the rule.**

- `compiler/type_patterns.bone`, `same`: matches on `actual` and tests
  `wanted` with `is` in every arm, where `match (actual, wanted)` with tuple
  arms is the natural form. `compiler/README.md` names this in its friction
  notes.
- `compiler/type_expressions.bone:561-567`: two one-arm matches joined by
  `||` (`match (left, right) { (plain(l), _) => … _ => false } || match
  (left, right) { (_, plain(r)) => … _ => false }`), because the second
  tuple arm cannot follow the first.
- Three tuples bound to `found` only so that the block can end with the
  name: `compiler/type_calls.bone:228`, `compiler/type_rules.bone:510` and
  `:515`.
- Fourteen commas between arms or `fails` lines, required because the next
  line begins with `(`, in seven programs: `range_patterns`,
  `failure_fails_clause_patterns` (four), `match_bool_and_tuple_patterns`,
  `option_match`, `list_literal_later_element_decides`, `or_patterns`,
  `literal_patterns`. They stay valid.

No code bent around `BONE-PARSE-015` can be counted: a block statement after
a name is simply never written.

**Experiment.** A parser with the proposed rule for `(` (a line break before
`(` ends the postfix chain) and `BONE-PARSE-015` disabled was built outside
the repository from 0312bb1c (not committed). With it:

- `ctest -LE slow` (default build): 60 of 61 pass; the failure is
  `test_multiline_record_return_rejected` in `tests/frontend_tests.c`, which
  asserts `BONE-PARSE-015`. With only the `(` rule, all 61 pass.
- `bone check compiler` and `bone test compiler` pass, and every
  `examples/*` package checks.
- `bone inspect` and `bone fmt --stdout` print the same output for all 1085
  files as the unchanged compiler.
- The `match (a, b)` above with three tuple arms, `(y, y)` at the end of a
  block, and a block statement after `x = y` all check.

**The formatter already prints the new reading.** `bone fmt` indents a line
that begins with `(` as a new statement, not as a continuation, because `(`
is not a binary operator. `return g` followed by `    (x)` is printed as

```bone
    return g
    (x)
```

which looks like two statements and is today one call. After the change it
is two statements, and the text means what its layout shows.

**Other languages.** Swift and Kotlin read a `(` on a new line as the start
of a new expression, not a call; Go's semicolon insertion has the same
effect. JavaScript continues the call, and "a line that begins with `(`" is
its best known automatic-semicolon hazard. Bone's current rule is the
JavaScript one, though Bone does not otherwise behave like JavaScript: `[`
already follows Swift.

### Whitespace, newlines and keywords

The owner has said that whitespace should not matter in general, and that
keywords stay reserved. Both hold under this design, given what Bone already
is:

- Bone has no semicolons; a newline is its statement separator (Lexical
  rules), its arm separator (beside the comma), and it decides where the
  value of `return` and an index end. So a newline is not whitespace in
  Bone; spaces, tabs and indentation are, and they never matter.
- The newline rules follow one principle: **at a line start, a token that
  can begin an item begins one; a token that can only continue, continues.**
  Binary operators other than `-`, `.`, `with`, `is`, `=>` and `|` in a
  pattern cannot begin an expression, so a line that begins with them
  continues the one before. `(`, `[` and `{` can begin an expression (a
  parenthesized expression or tuple, a list, a block), so they begin one.
  `[` already does; this design makes `(` and `{` do the same. `-` is the one
  token that is both, and its rule stays as it is (section 7).
- The alternative to a newline rule is a separator or a marker: a `;`, a
  keyword that introduces arms (`case`), or one that introduces a block
  statement (`do { … }`). Each new keyword takes a name from every program,
  because keywords are reserved. The newline rule costs no name and no
  token, and removes rules instead of adding them.

## 4. Decisions for the owner

1. **When does a `(` that begins a line continue the expression before
   it?**
   *Recommendation:* (a) **never**: a newline ends the expression before
   `(` everywhere, as before `[` and `{` today. One sentence in the
   specification, one test of a line break in each parser's postfix loop,
   and the `() =>` and fails-guard lookaheads before `(` are deleted. It
   breaks nothing in the repository. What it rejects: a call whose
   arguments start on the next line,
   ```bone
   let total = add
       (first, second)
   ```
   becomes `add` (a function value) and a dropped tuple
   (`BONE-TYPE-043`), and inside brackets `f(g` / `(x))` is `BONE-PARSE-001`
   ("expected ',' between arguments; found ("). Neither shape occurs in the
   repository, and `bone fmt` never produces it.
   *Alternatives:*
   (b) **only in statement and arm positions**: a `(` at the start of a line
   ends the expression only outside every bracket opened since the
   statement or arm value began, as `-` does in arms today. It keeps
   `f(g` / `(x))` working, which nobody writes, at the price of a rule that
   depends on bracket depth (a scan like `bone_parser_at_next_arm` on every
   `(`) and of `(` behaving unlike `[` and `{`, which already end the
   expression inside brackets too.
   (c) **keep the rule, fix arms only**: generalize the `() =>` lookahead so
   that a line beginning with `(` whose matching `)` is followed by `=>`,
   `if` or `|` starts the next arm. Arms work; a block still cannot end with
   a tuple, an `if` statement still cannot be followed by one, `fails`
   lines keep their lookahead, and the parser gains a bracket-matching scan
   instead of losing three special cases.

2. **A block statement after a statement that ends in a name.**
   *Recommendation:* delete `BONE-PARSE-015` in both parsers. A `{` that
   begins a line already never begins a record literal; with the check gone
   it begins the block statement that is written. A record literal whose
   `{` was put on the next line is still an error, reported where it goes
   wrong: `let p = Point` / `{ x = 1, y = 2 }` is `BONE-PARSE-011` at the
   comma, `{ x = 1 }` alone `BONE-RESOLVE-002` at `x` (or `BONE-TYPE-033`
   for the type name used as a value). The code is retired, not reused.
   *Alternatives:* (a) keep `BONE-PARSE-015` but only when the block that
   follows looks like record fields (`{ name =` or `{ name,`), a lookahead
   for a mistake no file in the repository makes; (b) a keyword for block
   statements (`do { … }`), which costs a reserved word.

3. **Do patterns follow the same rule?**
   *Recommendation:* yes: the `(` of a variant pattern and the `{` of a
   record pattern are on the line of the name, and at the start of a line
   they begin something new. Then a pattern line of a `fails` block ends at
   the end of its line by this rule, and the fails-guard test in the pattern
   parser (`bone_parser_alternative`'s "a bare name ends a `fails`
   pattern line when the next line is a guard") and the one in
   `bone_parser_at_fails_guard` go. No pattern in the repository puts its
   `(` or `{` on the next line.
   *Alternative:* leave patterns alone; the two lookaheads stay.

4. **What else stays as it is?**
   *Recommendation:* everything else. `-` keeps its rule (it continues a
   subtraction, except that in a `match` or `recover` arm value outside any
   bracket it starts the next arm); `|` continues a pattern; binary
   operators, `.`, `with` and `is` continue; brackets the grammar requires
   after a keyword or a header (`if c` / `{`, `match x` / `{`,
   `all x in xs` / `{`, `function` / `(` of a lambda, declaration headers)
   are not postfix and are unaffected; and a record literal in the condition
   of an `if` or `while` or a `match` value still needs parentheses.
   *Alternative:* fold `-` into the principle of section 3 too (a `-` that
   begins a line always begins something new). That breaks multi-line
   subtractions written with a leading `-`, so it needs its own count and
   decision (section 9).

5. **Diagnostics for the rejected shapes.**
   *Recommendation:* no new code and no special message. The errors that
   fall out (`BONE-TYPE-043` for the dropped callee, `BONE-PARSE-001` inside
   brackets) point at the right line, and no file in the repository hits
   them.
   *Alternative:* in both parsers, when a separator is expected and the
   token found is a `(` or `{` that begins a line right after an
   expression, append "; a call's '(' and a record literal's '{' go on the
   line of what they follow" to the `BONE-PARSE-001` message.

6. **Existing workarounds.**
   *Recommendation:* rewrite the five sites in `compiler/` (section 3) in a
   second commit, as the self-hosted compiler is where the language is
   dogfooded, and remove the friction note from `compiler/README.md`. Leave
   the fourteen commas in `tests/programs`: commas between arms stay valid
   and those programs test them.
   *Alternative:* leave `compiler/` as it is.

## 5. Specification text

All in `docs/specification.typ`. Add "Decided by the owner on <date>." to
the first one when approved.

**Lexical rules**, the statement-separator item. Replace the last two
sentences ("The `[` of an index MUST be on the same line as what it indexes;
a `[` at the start of a line begins a list literal. Likewise a `(` at the
start of a line continues the previous expression as a call.") with:

> A newline ends an expression before `(`, `[` and `{`: the `(` of a call,
> the `[` of an index and the `{` of a record literal MUST be on the same
> line as what they follow, and a `(`, `[` or `{` that begins a line never
> continues the expression before it. At the start of a statement it begins
> a parenthesized expression or tuple, a list literal or a block, so a block
> may end with `(low, high)` on a line of its own and a block statement may
> follow any statement. The same holds in patterns for the `(` of a variant
> pattern and the `{` of a record pattern. Spaces, tabs and indentation never
> matter.

**Records**, after "It is constructed with every field given, by name;
`Point { x, y }` is shorthand for `Point { x = x, y = y }`.", add:

> The `{` is on the line of the type name (@lexical).

**Patterns**, the paragraph on arm separators. Replace "A line that begins
with `(` continues the arm value before it, so a tuple pattern after an arm
value on the line above needs the comma. A line that begins with `-` starts
the next arm." with:

> A line that begins with `(` starts the next arm, since a `(` at the start
> of a line never continues an expression (@lexical), so every arm may begin
> with a tuple pattern. A line that begins with `-` starts the next arm.

**Recover**, the item on arm separators. Replace "As in `match`, a line that
begins with `(` continues the expression before it, so a tuple pattern after
an arm value needs the comma; a line that begins `() =>` or `-` starts a new
arm." with:

> As in `match`, a line that begins with `(`, including `() =>`, or with `-`
> starts a new arm.

**Contracts on failure**, the item on lines. Replace "a new line that has a
`when` starts the next guard even when it begins with `(` or `-`." with:

> a new line that has a `when` starts the next guard even when it begins
> with `-`.

**Grammar notes.** Replace "The `[` of an index is on the same line as the
expression before it; a `[` that begins a line starts a literal." with:

> The `(` of a call, the `[` of an index, the `{` of a record literal, and
> the `(` and `{` after the name in a pattern are on the line of what they
> follow; a `(`, `[` or `{` that begins a line never continues what is
> before it.

**Changes** (the version-history list), add:

> - A newline ends an expression before `(` and `{` as it did before `[`:
>   a line that begins with `(` is no longer a call, so arms may begin with
>   tuple patterns and blocks may end with tuples, and a block statement may
>   follow any statement (`BONE-PARSE-015` is retired) (@lexical).

Also update `docs/data-layer.md` (the "places" paragraph and the known-limits
item "A `(` at the start of a line continues the previous expression as a
call") and `docs/failure.md` (the paragraph on arm separators, which repeats
the specification), and delete the ROADMAP "Known gaps" item "A block
statement cannot follow a statement that ends in a name".

## 6. Diagnostics

- `BONE-PARSE-015` is retired: removed from `src/parser.c`,
  `compiler/parse_statements.bone` and `tests/frontend_tests.c`. Its number
  is not reused.
- No new codes. What a misplaced `(` or `{` produces is listed in decisions
  1 and 2; the optional message refinement is decision 5.

## 7. Formatter

No code change in `src/formatter.c` or `compiler/format.bone`.

- `bone fmt` never moves line breaks (Canonical form). Under the new rule a
  file that parses has no call whose `(` and no record literal whose `{`
  begins a line, so the formatter cannot print one: there is none in its
  input, and it adds no line breaks.
- The indentation it already gives a line that begins with `(` (the
  statement's level, since `(` is not a binary operator) is the right one
  for the new reading, as section 3 shows.
- The other printers of Bone text (the contract view, `bone show`, `bone
  patch`, `bone merge`) copy source text, and the value renderers (test
  failures, `--evidence`, entry arguments) print a literal on one line.
- Tests (section 8) pin both: a `(` line after a statement stays at the
  statement's indentation, and a record literal and a call keep their
  bracket on the line of what they follow.

## 8. Parser notes

Both parsers change in one commit, since `tests/compiler_front_end.py`
compares their diagnostics on every corpus file.

**`src/parser.c`**

- Postfix loop (around line 2539): the `(` branch gets the same
  `!bone_parser_has_line_break(…)` condition as the `[` branch (around line
  2581) and the `{` branch (around line 2633). The `() =>` lookahead and the
  `bone_parser_at_next_fails_guard` call inside the branch are deleted.
- `bone_parser_check_multiline_record` (around line 3018) and its six calls
  (`let`/`var`, `panic`, `fail`, `return`, expression statement, assignment
  right side) are deleted.
- Patterns: in `bone_parser_alternative` (around line 1590) the
  fails-guard early return is replaced by the line-break test: after a name,
  a `(` or `{` that begins a line ends the pattern. In
  `bone_parser_at_fails_guard` (around line 3507) the shape test asks
  "`(` or `{` on the same line" instead of calling
  `bone_parser_at_next_fails_guard`.
- `bone_parser_at_next_fails_guard` keeps one caller: the `-` test in the
  binary-operator loop (around line 2983). `bone_parser_at_next_arm` is
  unchanged.

**`compiler/` (the Bone parser)**

- `parse_expressions.bone`, `postfix` (around line 276): the `left_paren`
  branch gains `&& !line_break(p, value_end, current(p).start)`, as the
  `left_bracket` and `left_brace` branches have; the `() =>` test and the
  `at_next_fails_guard` test go.
- `parse_statements.bone`: `check_multiline_record` and its six calls go.
- `parse_patterns.bone`, `alternative` (around line 142): the fails-guard
  early return becomes the line-break test before `(` and `{`.
- `parse_declarations.bone`, `at_fails_guard`: the shape test uses the
  line-break test instead of `next_fails_guard`. `next_fails_guard` and
  `at_next_fails_guard` remain for `-` (`parse_expressions.bone`, around
  line 68).

## 9. Tests

- **Program** `tests/programs/newline_before_paren_and_brace/` (interpreter
  and Wasm): a `match (a, b)` with four tuple arms on their own lines and no
  commas; a `recover` with an error arm, then `() =>`, then a tuple-pattern
  arm, without commas; a block whose value is a tuple on the line after a
  `let`; an `if` statement followed by a tuple as the block's value; a block
  statement after `total = subtotal`; a `fails` block with a guard followed
  by a pattern line `(code, true)` without a comma. It prints the values.
- **`tests/frontend_tests.c`**: replace `test_multiline_record_return_rejected`
  with tests that `g` / `(x)` parses as two statements, that `f(g` / `(x))`
  is `BONE-PARSE-001` at the `(`, that `x = y` / `{ … }` is an assignment
  and a block, that `return Pair` / `{}` reports no `BONE-PARSE-015`, and
  that in a `match` arm `some` / `(x) =>` is not one pattern.
- **`tests/formatter_tests.c`**: the case beside the existing "a `[` on a
  new line stays a list literal": `ys` / `(1, 2)` and `x = y` / `{ … }`
  format unchanged, at the statement's indentation.
- The slow `compiler_front_end`, `compiler_resolver` and `compiler_typecheck`
  runs confirm the Bone parser agrees with the C one on the corpus,
  including the new program.
- The fast suite in the default and the Wasm-enabled build.

## 10. Commit plan

1. **Newline before `(` and `{`** (both parsers, decisions 1 to 3): the
   parser changes of section 8, the deletion of `BONE-PARSE-015`, the tests
   of section 9, the specification text of section 5, `docs/data-layer.md`,
   `docs/failure.md`, and the ROADMAP known-gap line. Fast suite in both
   builds, and the three slow compiler comparisons.
2. **Use it in `compiler/`** (decision 6): `same` in `type_patterns.bone` as
   one `match (actual, wanted)`; the two matches in
   `type_expressions.bone:561` as one; the three `let found = (…)` / `found`
   as tail tuples; the friction note in `compiler/README.md` removed. The
   slow compiler comparisons again.

## 11. Not now

- **`-` at the start of a line** outside arms. It continues a subtraction;
  making it begin a new statement everywhere would finish the principle of
  section 3 but changes multi-line arithmetic that may be written with a
  leading `-`. Count those sites and decide separately.
- **Record literals in conditions.** A record literal in the condition of
  an `if` or `while` or a `match` value still needs parentheses; that rule
  is about `{` on the same line and is not touched here.
- **Declarations.** A `(` or `{` that begins a line inside a declaration
  header (parameters, a record's fields, a function body after its clauses)
  is grammar, not postfix, and stays allowed.
- **A migration diagnostic** for a call split before its `(`: no file
  needs one.
