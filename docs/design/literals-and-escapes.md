# Design: character literals, escapes and text lines

Status: accepted with the change below and implemented, 2026-12-15. The
final rules, raw text literals included, are in `docs/specification.typ`
(@lexical, @patterns, @unhandled); where this document differs, the
specification holds.

> **Owner's decisions, 2026-12-15.** All recommendations in §4 are accepted
> except decision 5: raw and multi-line text uses the C++ form instead of `\\`
> text lines. `R"(…)"`, or `R"delim(…)delim"` with a delimiter of up to 16
> characters (no spaces, parentheses or backslashes), holds every byte between
> the parentheses verbatim, line breaks included (a CRLF in the file is read
> as LF), with no escapes and no indentation stripped. The formatter never
> changes its contents. The sections below that describe `\\` text lines are
> superseded by this note; the implementation records the final rules in the
> specification.

## 1. Summary

- **Character literals.** `'a'`, `'"'`, `'\n'`, `'é'`, `'\u{1F600}'` are
  `Int64` literals whose value is the code point of the one character they
  hold. There is no `Char` or `Byte` type (owner's decision, 2026-12-14): a
  character literal is an integer literal everywhere, in expressions, bytes
  literals, contracts, patterns and range bounds. For ASCII the code point is
  also the UTF-8 byte, so `input[at] == '{'` reads the byte.
- **Closed range patterns.** `'a' ..= 'z'` matches both bounds. A half-open
  range whose high bound is a character literal (`'a' .. 'z'`) is rejected
  with a hint, since it almost certainly means to include `'z'`. `..` keeps
  its meaning everywhere.
- **Escapes.** One escape table for text and character literals: `\n \r \t
  \\ \" \'` and `\u{X…}` with one to six hexadecimal digits naming a Unicode
  scalar value. No `\0`, `\b`, `\f`, `\x`, or octal: `\u{0}`, `\u{8}` and
  `\u{C}` say the same thing. A surrogate or a value above `0x10FFFF` is a
  compile-time error. A literal's bytes must be well-formed UTF-8.
- **Text lines.** A line whose first token is `\\` is a raw text line: its
  content is every byte after `\\` up to the end of the line, with no
  escapes. Consecutive text lines form one text literal, joined with line
  feeds, with no final line feed. This is Bone's raw literal and its
  multi-line literal at once, and the formatter can indent it freely.
- **Rendering.** Diagnostics and unhandled failures render the other
  control characters of a text as `\u{…}`, so every rendered text is a
  literal that reads back to the same value.

**What self-hosting and the tools need.** 58 lines of
`examples/json/read.bone` and 32 of `examples/lexer/lexer.bone` hold
hexadecimal byte constants; each is a character the reader has to look up (`0x7B` is `{`, `0x5C` is `\`). A Bone
parser written in Bone matches on punctuation bytes in every function, and
its contracts say `requires { source[at] == 0x22 }`, which the contract view
shows as written: `'"'` there is the contract a reviewer can read without a
table. The UTF-8 and hex-digit tables in the JSON reader are ranges that the
Unicode standard and every reference write closed (`C2..DF`, `0..9`); with
half-open patterns they become `0xC2 .. 0xE0` and `0x30 .. 0x3A`, an
off-by-one waiting to happen.

The Bone lexer and parser must also decode the literals they read, and a
formatter or contract view written in Bone must write them back. A small,
regular escape table (seven escapes, one of them general) is one `match` in
each direction; `\u{…}` decodes with `to_int_base(digits, 16)` and
`code_point_text`. The Wasm binary writer needs bytes, not text: `[0x00,
'a', 's', 'm']` is its magic number, and section names go through
`to_bytes`, which is constant time.

Tests are where raw text pays: the parser's tests are Bone source, and the
JSON tests are JSON. Today `examples/json/tests.bone` writes `"{\"a\" 1}"`
on 26 lines, and a parser test would write a whole function on one line full
of `\n`. Text lines take both verbatim.

Before and after, from `examples/json/read.bone` and `examples/lexer`:

```bone
0x2D | 0x30 .. 0x3A => try parse_number(input, text, inout at)
'-' | '0' ..= '9' => try parse_number(input, text, inout at)

0x41 .. 0x47 => byte - 0x37
'A' ..= 'F' => byte - 'A' + 10

return (byte >= 0x61 && byte <= 0x7a) || (byte >= 0x41 && byte <= 0x5a) || byte == 0x5f
return byte is 'a' ..= 'z' | 'A' ..= 'Z' | '_'

let source =
\\module demo
\\
\\function answer() -> Int64 effects { pure } { return 42 }
```

## 2. How it fits the compiler

- **Lexer.** `'` and `\` are invalid bytes today (`BONE-LEX-001`), so both
  forms are new tokens, `BONE_TOKEN_CHARACTER` and `BONE_TOKEN_TEXT_LINE`,
  and no valid program changes meaning. `..=` becomes one token
  (`x ..= y` is a syntax error today, so again nothing changes meaning).
  Escape checking moves into one function used for text and character
  literals and for program arguments.
- **Values are decided in the front end.** A character literal's value is
  computed where `bone_integer_literal_value` computes a decimal or
  hexadecimal one; a text literal's bytes by one decoder shared by the IR
  and the type checker's pattern comparison. Both back ends consume the IR's
  constants, so they agree by construction; there is no run-time behavior
  to specify beyond what the constants already have.
- **Formatter and canonical form.** `bone fmt` keeps every literal's
  spelling, as it keeps `0x7f`: `'a'` is not rewritten to `97`, nor `"\u{e9}"`
  to `"é"`. It indents a text line like any line, and never changes the bytes
  after `\\`, including trailing spaces. Fingerprints are computed from
  canonical text, so `'a'` and `97` are different declarations with the same
  behavior, as `0x61` and `97` are now.
- **Contract view and patches.** The contract view copies tokens, so a
  contract shows `'['` where the source says `'['`. `bone diff`, `bone patch`
  and `bone merge` work on canonical text and need nothing new.
- **The Bone lexer example** must learn both tokens in the same commit as
  the C lexer: `tests/lexer_example.py` compares the two lexers' counts on
  every corpus file, so the first corpus program with `'a'` would fail it.
- **Interpolation (Later).** `{` stays an ordinary character. An
  interpolation, if one is designed, would use an escape such as `\(…)`,
  which is an error today; nothing proposed here takes that room. Text lines
  never interpolate.

## 3. Proposed specification text

The fragments below are written to be pasted into `docs/specification.typ`
at the places named.

### 3.1 Lexical rules (@lexical)

Replace the bullet "*Text literals* are written in double quotes. …" with:

````typst
- *Text literals* are written in double quotes, on one line. Braces in a text literal are ordinary characters. A line break or the end of the file before the closing quote is `BONE-LEX-002`.
- *Escapes.* In text and character literals, `\n`, `\r` and `\t` are a line feed, a carriage return and a tab; `\\`, `\"` and `\'` are the character after the backslash; and `\u{h}`, where `h` is one to six hexadecimal digits in either case, is the character with code point `h`. The code point MUST be a Unicode scalar value: at most `0x10FFFF` and outside `0xD800`–`0xDFFF`. `\u` without braces, with no digit, more than six digits or a character other than a hexadecimal digit, or with a value that is not a scalar value, is `BONE-LEX-006`. Any other character after `\` is `BONE-LEX-003`; there is no `\0`, `\b`, `\f`, `\x` or octal escape (write `\u{0}`, `\u{8}`, `\u{C}`). In a text literal `\u{h}` stands for the UTF-8 encoding of the character, so `"\u{E9}"` and `"é"` are the same text. Every literal's bytes, as written in the file, MUST be well-formed UTF-8 (`BONE-LEX-007`).
- *Character literals* are one character, or one escape, in single quotes: `'a'`, `'"'`, `'\''`, `'\n'`, `'é'`, `'\u{1F600}'`. A character literal is an `Int64` literal whose value is the character's code point, and it may stand wherever an integer literal may, including patterns and the bounds of ranges: `'a'` is 97, `'é'` is 233 and `'\u{1F600}'` is 128512. A character is one Unicode scalar value, so `'é'` written as `e` followed by a combining accent is two characters. An empty literal, more than one character, a `'`, a line break or the end of the file before the closing quote is `BONE-LEX-005`. For a character below 128 the code point is also its UTF-8 byte, so `bytes[i] == '{'` compares a byte; a character literal of 128 or more as an element of a bytes literal is `BONE-TYPE-041`, since its code point is not the byte the reader sees (write `to_bytes("é")`). There is no `Char` type (@text).
- *Text lines.* A `\\` begins a text line: its content is every byte after the `\\` up to the end of the line, without escapes, so `\\{"a": "\n"}` holds a backslash and an `n`. Text lines on consecutive lines, with nothing but indentation before each `\\`, form one text literal: their contents joined with line feeds, without a final line feed, whatever line ending the file uses. A blank line or a comment line ends the literal. A text literal of text lines may stand wherever an expression may; since it runs to the end of its line, what follows it goes on the next line. It is not a pattern (`BONE-PARSE-016`): match on a quoted text literal. A single `\` outside a literal remains `BONE-LEX-001`.
````

### 3.2 Canonical form (@canonical)

Add after "It keeps tokens, comments, …":

````typst
It keeps the spelling of every literal: `'a'`, `97` and `0x61` stay as written, and so do escapes. It indents a text line like any other line and never changes the bytes after `\\`, trailing spaces included.
````

### 3.3 Operators (@expressions)

Replace "`..`, which only separates the bounds of a range in a `for` loop or a
quantifier, so" with:

````typst
`..`, which only separates the bounds of a range in a `for` loop, a quantifier or a pattern, and `..=`, which only separates the bounds of a closed range pattern (@patterns), so
````

### 3.4 Text (@text)

Replace "There is no `Char` type: a character is a `Text`, and a code point
an `Int64`." with:

````typst
There is no `Char` type: a character is a `Text`, and a code point an `Int64`, written as a character literal, `'é'` (@lexical).
````

### 3.5 Pattern matching (@patterns)

In the list of patterns, replace the literal and range items with:

````typst
- an `Int64` literal, `0`, `1_000`, `-1`, `0x7B` or `'{'`, and a `Text` literal, `"add"`, written as in an expression (@literals) and matching the one value they name; the `-` of a negative literal belongs to the pattern, which has no other arithmetic;
- an `Int64` range, `0 .. 10`, which matches the integers from the first literal up to but not including the second, and a closed range, `'a' ..= 'z'`, which matches both bounds and the integers between.
````

Append to the paragraph *Ranges*:

````typst
`low ..= high` is the closed range: it matches the values from `low` to `high`, both included, and MUST have `low <= high` (`BONE-MATCH-001` otherwise); `5 ..= 5` matches 5 alone. The bounds of either kind are any `Int64` literals, decimal, hexadecimal or character, and may be mixed: `'0' ..= 0x39`. A half-open range whose high bound is a character literal is `BONE-PARSE-016`, whose message suggests `..=`: `'a' .. 'z'` would leave out `'z'`. `..=` is not a range in a `for` loop or a quantifier (`BONE-PARSE-030`). Decided with the owner on <date>.
````

Add to the listing "Alternatives and ranges":

````typst
public function hex_value(byte: Int64) -> Int64 effects { pure } {
    return match byte {
        '0' ..= '9' => byte - '0'
        'a' ..= 'f' | 'A' ..= 'F' => (byte - 'A') % 32 + 10
        _ => -1
    }
}
````

and to its test: `&& hex_value('7') == 7 && hex_value('c') == 12 && hex_value('g') == -1`.

### 3.6 Unhandled failure (@unhandled) and entry points (@entry)

In the rendering table, replace the `Text` row with:

````typst
([`Text`], [In double quotes, with `"`, `\`, line feed, carriage return and tab written `\"`, `\\`, `\n`, `\r`, `\t`, and every other code point below 32, and 127, written `\u{h}` in uppercase hexadecimal without leading zeros: `"\u{1B}[0m"`. Other bytes are written as they are.]),
````

In @entry, replace "with the escapes `\"`, `\\`, `\n`, `\r` and `\t`" with
"with the escapes of a text literal (@lexical)".

### 3.7 Diagnostics

Add to the table "Texts, bytes, lists, maps, `for` and quantifiers":

````typst
    ([`BONE-LEX-002`], [A text literal with no closing quote on its line.]),
    ([`BONE-LEX-003`], [An unknown escape in a text or character literal; an unterminated block comment.]),
    ([`BONE-LEX-005`], [A malformed character literal: empty, more than one character, or no closing quote on its line.]),
    ([`BONE-LEX-006`], [A malformed `\u{…}` escape, or one whose value is a surrogate or above `0x10FFFF`.]),
    ([`BONE-LEX-007`], [A text literal, character literal or text line whose bytes are not well-formed UTF-8.]),
    ([`BONE-TYPE-041`], [Also: a character literal of 128 or more as an element of a bytes literal.]),
````

and to the patterns table: `BONE-PARSE-016` "Also: a half-open range whose
high bound is a character literal; a text line as a pattern",
`BONE-MATCH-001` "Also: a closed range with `low > high`", `BONE-PARSE-030`
"Also: `..=` in a `for` or quantifier header". A character literal compared
with or matched against a `Text` gets the existing type or `BONE-MATCH-001`
error, whose message adds that `'a'` is an `Int64` code point and `"a"` a
text.

In the Later table, the interpolation row's "waits on" becomes: "waits on a
design; `{` stays ordinary, and an escape such as `\(` is free for it."

## 4. Decisions for the owner

1. **What does `'é'` denote?** Recommendation: the code point, for every
   scalar value, as an `Int64` literal; a non-ASCII character literal in a
   bytes literal is an error, the one place a byte is certainly meant.
   Alternatives: (a) ASCII only, everything else written in hexadecimal,
   which never confuses a byte with a code point but cannot name `'€'`
   readably where code points are compared (`code_point_at`); (b) two forms,
   `'é'` the code point and `b'a'` an ASCII byte, which adds syntax for a
   distinction the type system does not make.
2. **Which escapes?** Recommendation: `\n \r \t \\ \" \'` and `\u{h}`, the
   same in text and character literals and in program arguments; `\'` is
   accepted in texts so one table serves both. Alternatives: (a) also `\0`
   (Rust, Swift), which only saves `\u{0}` in texts, since an `Int64` NUL is
   `0`; (b) also JSON's `\b \f \/`, rarely written in source; (c) `\xHH`,
   which in a text could produce invalid UTF-8 unless limited to ASCII.
3. **Invalid code points.** Recommendation: `\u{D800}`–`\u{DFFF}` and values
   above `0x10FFFF` are compile-time errors, and so is a literal whose bytes
   in the file are not well-formed UTF-8 (today such bytes are accepted and
   become the text's bytes). So every text a literal denotes is valid; texts
   from the host keep their byte-wise rules. Alternatives: (a) check only the
   escapes; (b) decode a surrogate escape to U+FFFD, as `code_point_at` does
   for invalid bytes, which hides a mistake.
4. **Ranges of characters.** Recommendation: add the closed range pattern
   `low ..= high`; keep `..` in patterns; reject a half-open range whose high
   bound is a character literal. Alternatives: (a) `..=` also in `for` loops
   and quantifiers, a second spelling where `0 .. length(xs)` is the idiom;
   (b) make pattern ranges closed only, replacing `..` there (the 2026-12-14
   rule; the corpus and `examples/json` would be migrated); (c) no change,
   writing `'a' .. '{'`.
5. **Raw and multi-line text.** Recommendation: `\\` text lines (Zig's
   form) as the only raw and multi-line literal, joined with line feeds and
   without a final one (`+ "\n"` adds it). They need no closing delimiter,
   cannot contain a terminator to escape, are lexed like a `//` comment, and
   leave indentation to the formatter. Alternatives: (a) also `#"…"#`, an
   inline one-line raw literal, if the converted JSON tests show many short
   inline cases (it can be added later without breaking anything); (b)
   Rust's `r#"…"#`, which may span lines with its indentation inside the
   value; (c) Swift's `"""…"""` with indentation stripped up to the closing
   delimiter, more rules for the lexer and the formatter; (d) a final line
   feed after every text line.
6. **Rendering texts.** Recommendation: render the control characters other
   than line feed, carriage return and tab (and DEL) as `\u{h}`, in the
   interpreter, the Wasm runtime, the JavaScript host and the program
   description, so a rendered text is always a literal that reads back to
   the same value and a terminal never receives an escape sequence from a
   diagnostic. Alternatives: (a) keep printing them raw, as now.

## 5. Implementation sketch

| # | Commit | Size (C, about) |
| --- | --- | --- |
| 1 | Escapes: one checker in `lexer.c` for `\'` and `\u{…}` (LEX-003, 006), the UTF-8 check (LEX-007), and `bone_text_literal_value`, a decoder shared by `ir.c` (replacing `bone_ir_decode_string`), the type checker's literal pattern comparison, test labels and `entry_arguments.c`. | 150 |
| 2 | Character literals: `BONE_TOKEN_CHARACTER` (LEX-005); `bone_integer_literal_value` decodes it; the parser maps it to an integer expression, literal pattern and range bound (not to a tuple index `.0`); the bytes-literal check (TYPE-041); formatter spacing as for integers. The Bone lexer example and `bone_lexer_counts` gain the kind `character`. | 90 + 30 Bone |
| 3 | Closed ranges: the `..=` token; the parser builds a range with an inclusive flag; the IR stores every range with inclusive bounds (`low .. high` becomes `[low, high - 1]`, which cannot underflow since `low < high`), so the interpreter, the Wasm emitter and coverage checking handle one kind; the half-open character check (PARSE-016). | 70 |
| 4 | Text lines: `BONE_TOKEN_TEXT_LINE` from `\\` to the end of the line; the parser joins consecutive lines into one text literal and rejects one in a pattern; the formatter needs no change beyond spacing. The Bone lexer example gains `text_line`. | 60 + 15 Bone |
| 5 | Rendering: the interpreter, `program_description.c`, the Wasm runtime's text renderer and `host/bone.mjs`. | 40 |
| 6 | `examples/json` and `examples/lexer` use the new literals; JSON tests and a parser-style test use text lines. Timings are rerun to show no change. | Bone only |

Each commit carries its specification text, tests and doc updates, and passes
the fast suite in the default, Wasm and ASan builds; commits 2 and 4 also
`lexer_example` (slow). About 400 lines of C, most in the lexer and parser.
Commit 1 is independent of the others; 3 depends on 2 only for its tests.

## 6. Tests

- `tests/programs/literal_characters`: `'a' == 97`, `'\'' == 39`, `'é' ==
  233`, `'\u{1F600}' == 128512`, `[0x00, 'a', 's', 'm'] == to_bytes("\u{0}asm")`,
  a `match` with characters, alternatives and `..=` ranges including one
  ending at `0x7FFF_FFFF_FFFF_FFFF`, `x is '0' ..= '9'`, and a character in
  a `requires` that is violated, so the message shows the location in both
  back ends.
- `tests/programs/literal_text_escapes`: `"\u{48}\u{e9}" == "Hé"`,
  `byte_length("\u{1F600}") == 4`, `"\'" == "'"`, `length("\u{0}") == 1`,
  and `"\u{E9}"` as a literal pattern matching `"é"`.
- `tests/programs/literal_text_lines`: a multi-line literal compared with
  its quoted spelling, backslashes and quotes kept, no final line feed, a
  text line as a call argument, and Bone source passed to `to_bytes`.
- Rejections, in the corpus with expected `stderr` or in `frontend_tests.c`:
  `''`, `'ab'`, `'''`, an unterminated `'a` (LEX-005); `\u{D800}`,
  `\u{110000}`, `\u{}`, `\u{1234567}`, `\u41` (LEX-006); `"\b"`, `'\0'`
  (LEX-003); an invalid byte inside a literal (LEX-007); `['é']` as bytes
  (TYPE-041); `'a' .. 'z'` and a text line as a pattern (PARSE-016);
  `'z' ..= 'a'` (MATCH-001); `for i in 0 ..= 9` (PARSE-030); `'a'` against a
  `Text` (MATCH-001).
- Formatter: `bone fmt` keeps `'a'`, `0x61` and `"\u{e9}"`, indents text
  lines inside a call and keeps their trailing spaces; a CRLF file's text
  lines join with line feeds.
- Rendering: an unhandled failure carrying `"\u{1B}x"` prints
  `"\u{1B}x"` in both back ends, and the printed value passed back as an
  entry argument reads as the same text.
- `lexer_example` counts agree with the C lexer on the new corpus files.

## 7. What it does not do

- No `Char` or `Byte` type, and no byte-string literal such as `b"asm"`:
  `to_bytes("asm")` is constant time, and a bytes literal takes characters.
- No `\0`, `\b`, `\f`, `\v`, `\a`, `\e`, `\x` or octal escapes, and no
  escapes in text lines.
- No indentation stripping, no inline raw literal (see decision 5), and no
  quoted literal that spans lines.
- No interpolation; no grapheme literals (`'é'` with a combining accent is
  two characters); no non-ASCII identifiers.
- No `..=` in `for` loops or quantifiers, and no change to `..`.
- Integers are still rendered in decimal: a failure carrying `'['` shows
  `91`. Program arguments of type `Int64` do not accept `'a'`.
