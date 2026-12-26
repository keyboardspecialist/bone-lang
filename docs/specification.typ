#let umber = rgb("3b322a")
#let taupe = rgb("6e5e4b")
#let bone = rgb("cdbb93")
#let pale-bone = rgb("f3ebd8")
#let pale-ivory = rgb("f4efe4")
#let pale-sage = rgb("eef0e2")
#let pale-clay = rgb("f6e8e2")
#let ink = rgb("2b2621")
#let code-fill = rgb("f8f4ea")
#let stripe = rgb("f6f1e6")
#let table-rule = rgb("a89a83")
#let paper = rgb("fcf9f2")
#let sage = rgb("56683f")
#let clay = rgb("8e4f3c")
#let rule = rgb("d9cfbd")

#set document(
  title: "Bone Programming Language - Design Specification v0.1",
  author: "The Bone Project",
  date: datetime(year: 2026, month: 12, day: 14, hour: 12, minute: 0, second: 0),
  keywords: ("Bone", "programming language", "design specification", "effects", "contracts", "capabilities"),
)
#set page(
  paper: "us-letter",
  fill: paper,
  margin: (top: 0.78in, bottom: 0.72in, x: 0.78in),
  header: context {
    if counter(page).get().first() > 1 {
      set text(size: 7.5pt, weight: "semibold", fill: umber)
      grid(
        columns: (1fr, auto),
        [BONE PROGRAMMING LANGUAGE],
        [DESIGN SPECIFICATION v0.1],
      )
      v(-3pt)
      line(length: 100%, stroke: 0.5pt + rule)
    }
  },
  footer: context {
    if counter(page).get().first() > 1 {
      line(length: 100%, stroke: 0.5pt + rule)
      v(3pt)
      set text(size: 7.5pt, fill: taupe)
      grid(
        columns: (1fr, auto),
        [v0.1 / December 14, 2026],
        [#counter(page).display("1")],
      )
    }
  },
  numbering: "1",
)
#set text(font: "New Computer Modern", size: 9.2pt, fill: ink, lang: "en", region: "us")
#set par(justify: true, leading: 0.62em)
#set heading(numbering: "1.1", outlined: true)
#show heading.where(level: 1): it => {
  pagebreak(weak: true)
  block(above: 1.2em, below: 0.7em)[
    #set text(size: 19pt, weight: "bold", fill: umber)
    #it
    #v(3pt)
    #line(length: 100%, stroke: 1.2pt + bone)
  ]
}
#show heading.where(level: 2): it => block(above: 1.05em, below: 0.35em)[
  #set text(size: 13pt, weight: "bold", fill: taupe)
  #it
]
#show heading.where(level: 3): it => block(above: 0.8em, below: 0.25em)[
  #set text(size: 10.5pt, weight: "bold", fill: taupe)
  #it
]
#show raw.where(block: true): it => block(
  width: 100%,
  inset: 9pt,
  radius: 2pt,
  fill: code-fill,
  stroke: 0.4pt + rule,
  breakable: true,
)[#set align(left); #set text(font: "DejaVu Sans Mono", size: 7.35pt); #it]
#show table.cell.where(y: 0): set text(weight: "semibold", fill: white)
#show table: set par(justify: false)
#show figure.where(kind: "Listing"): set block(breakable: true)

#let callout(title, body, tone: pale-bone) = block(
  width: 100%,
  inset: (x: 10pt, y: 8pt),
  fill: tone,
  stroke: (left: 3pt + bone),
  radius: (right: 2pt),
  breakable: true,
)[#text(weight: "bold", fill: umber)[#title] #body]

// Status kinds: IMPLEMENTED, AGREED, PLANNED, SCHEDULED FOR REMOVAL.
#let status(kind, body) = {
  let fill = if kind == "IMPLEMENTED" { pale-sage } else if kind == "SCHEDULED FOR REMOVAL" { pale-clay } else { pale-ivory }
  let accent = if kind == "IMPLEMENTED" { sage } else if kind == "SCHEDULED FOR REMOVAL" { clay } else { taupe }
  block(
    width: 100%, inset: 8pt, fill: fill,
    stroke: (left: 3pt + accent), radius: (right: 2pt), breakable: true,
  )[#text(size: 7.5pt, weight: "bold", fill: accent)[#kind] #body]
}

#let spec-table(columns, header, rows) = table(
  columns: columns,
  inset: 6pt,
  stroke: 0.45pt + table-rule,
  fill: (x, y) => if y == 0 { umber } else if calc.even(y) { stripe } else { paper },
  table.header(..header.map(cell => table.cell(cell))),
  ..rows.flatten().map(cell => table.cell(breakable: false, cell)),
)

#let status-table(rows) = spec-table((1.6fr, 1fr), ([Feature], [Status]), rows)

#let listing(caption, body) = figure(
  kind: "Listing",
  supplement: "Listing",
  caption: caption,
  body,
)

#align(center)[
  #v(0.55in)
  #block(width: 1.1in, height: 0.11in, fill: bone, radius: 5pt)
  #v(0.24in)
  #text(size: 43pt, weight: "bold", fill: umber)[BONE]
  #v(0.12in)
  #text(size: 22pt, weight: "semibold", fill: taupe)[Programming Language]
  #v(0.25in)
  #line(length: 70%, stroke: 0.8pt + rule)
  #v(0.25in)
  #text(size: 17pt, weight: "medium", fill: umber)[Design Specification]
  #v(0.43in)
  #box(inset: (x: 18pt, y: 10pt), fill: pale-bone, radius: 3pt)[
    #text(size: 14pt, weight: "bold", fill: umber)[Version 0.1]
  ]
  #v(0.25in)
  #text(size: 12pt)[December 14, 2026]
  #v(0.6in)
  #text(size: 15pt, weight: "bold", style: "italic", fill: umber)[Read the bones, not the body.]
  #v(0.12in)
  #text(size: 10pt, weight: "bold", fill: taupe)[BARE BONES. HARD GUARANTEES.]
  #v(0.2in)
  #text(size: 8.5pt, weight: "semibold", fill: taupe)[A LANGUAGE FOR CONTRACT-BASED PROGRAMS]
  #v(1fr)
  #block(width: 85%, inset: 12pt, fill: pale-ivory, stroke: 0.6pt + taupe, radius: 3pt)[
    #text(size: 8.5pt, weight: "bold", fill: umber)[STATUS]
    #linebreak()
    #text(size: 9.5pt, weight: "semibold")[Draft. Not production-ready.]
    #linebreak()
    #text(size: 8pt)[Describes the language as decided. Every feature states whether it is implemented, agreed, planned, or scheduled for removal.]
  ]
]

#pagebreak()
#heading(level: 1, numbering: none, outlined: false)[Contents]
#outline(title: none, depth: 2, indent: 1.1em)

= Purpose <purpose>

Bone is a language for contract-based programs. A declaration's contract --- its types, effects, capabilities, `requires`, `ensures` and refinement predicates --- should say what the code means compactly enough that an agent or a reviewer can work from the contract instead of reading the implementation. A contract uses far less of an agent's context window than source text, and it makes the consequences of a change reviewable as a _contract delta_ rather than a line diff.

Three properties make that work, and every feature in this document is judged by them:

+ *Contracts are compact.* Tooling shows the contract surface of a package in a fraction of the size of its source (`bone contracts`, Chapter 11).
+ *Contracts are trustworthy.* Every accepted clause is checked, and each clause carries an honest evidence status. An unchecked claim is never presented as checked.
+ *Contracts are strong enough to carry meaning.* The language can state real postconditions over real data, not only sign checks on integers.

== Design rules

- *Authority is explicit.* A program can affect the outside world only through capability values it was handed. Importing a module grants names, never authority.
- *Effects are part of a function's type.* Public functions declare what they may do; private ones have it inferred.
- *Data has value semantics.* Values are copied, aggregates are immutable, and mutation is local (Chapter 5). There are no references, lifetimes or destructors.
- *Failure is an effect.* A function that can fail says so in its effect row; callers mark the call (Chapter 7).
- *Contracts are checked at run time*, in every execution. Static proof is not part of the language. What a function may write, like what it may do, is part of its signature and is checked when the program is checked (@write-sets). Decided by the owner on 2026-12-25.
- *One spelling.* There is one formatter and one canonical form, so diffs, fingerprints and merges are about meaning.
- *One target.* Programs compile to WebAssembly and run there.

== Reading this document

The words MUST, MUST NOT, SHOULD and MAY have their usual normative meaning. Every feature carries one of the following statuses, given in a status table at the end of each chapter or in a box next to the feature.

#spec-table(
  (1fr, 2.6fr),
  ([Status], [Meaning]),
  (
    ([Implemented], [The compiler accepts it and the WebAssembly back end runs it; the program corpus checks its observable behavior. Exceptions are stated where they apply.]),
    ([Agreed, not yet implemented], [The design is decided and written here; the implementation is in progress. The status tables name the features that have this status.]),
    ([Planned], [The intent is decided; the syntax and details are not. This document says what is intended and does not invent syntax.]),
    ([Scheduled for removal], [The current compiler accepts it, but it is not part of the language. No feature has this status at present; Appendix B lists what was removed and what replaced it.]),
    ([Later], [Not designed and not planned for now. Chapter 12 lists these with what each waits on.]),
  ),
)

Code listings are complete source files that the current compiler accepts, unless their caption says otherwise.

Appendix C lists what was added, changed and removed since the previous document, the Sol specification v0.3 (@changes).

== Influences

Bone borrows deliberately: effect rows from Koka; `requires`, `ensures` and `old` from Eiffel and Dafny; refined types from Ada/SPARK subtype predicates and Liquid Haskell; algebraic data types and exhaustive matching from ML and Rust; `borrow` and `inout` parameter modes from Swift; capabilities from the object-capability tradition (E, Pony); declaration identity from Unison; one canonical format from Go. Appendix B records what was considered and left out, and why.

= The language at a glance

A small package with two files: a domain module with a contract, and an entry point that receives console authority.

#listing([`bank/account.bone`: data, a pure predicate, a contracted mutation, and a test.], ```bone
module bank.account

public enum State {
    active,
    frozen,
}

public record Account {
    balance: Int64,
    state: State,
}

/// True when the account may pay out amount.
public function can_withdraw(account: Account, amount: Int64) -> Bool
effects { pure }
{
    return account.state == State.active && account.balance >= amount
}

/// Takes amount out of an active account that holds enough.
public function withdraw(account: inout Account, amount: Int64) -> ()
effects { pure }
requires {
    amount > 0
    can_withdraw(account, amount)
}
ensures {
    account.balance == old(account.balance) - amount
    account.state == old(account.state)
}
{
    account.balance -= amount
}

test "a withdrawal lowers the balance" {
    var account = Account { balance = 100, state = State.active }
    withdraw(inout account, 30)
    account.balance == 70
}
```)

#listing([`bank/main.bone`: the entry point. Console output needs the `Console` capability, which the standard prelude declares (@prelude).], ```bone
module bank.main

use bank.account.{Account, State, can_withdraw, withdraw}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    var account = Account { balance = 100, state = State.active }
    if can_withdraw(account, 30) {
        withdraw(inout account, 30)
        console.write("paid\n")
    }
}
```) <main-file>

What the declarations say:

- `withdraw` is `pure`: it performs no effects. It changes only its `inout` argument, and the caller sees the new value when it returns.
- Its `requires` clause is the caller's obligation; its `ensures` clause is the implementation's. Both are checked every time it runs. `old(account.balance)` is the balance on entry.
- `launch` can write to the console only because the host passed it a `Console` capability, and its effect row says exactly that: `console.write<console>`.
- `bone test bank` runs the test; `bone run bank` prints `paid` and exits with status 0. Calling `withdraw(inout account, 300)` instead stops the program with `requires contract was not satisfied` at the failing clause.

`bone contracts bank` prints the contract surface: the same declarations with their bodies removed (@contracts-view shows the `bank.account` module). For these two files the view is 701 bytes against 1,214 bytes of source (58%); the view of `examples/expense_policy` is 32% of its source, that of `examples/ledger` 34%, and that of `examples/game_of_life`, which is mostly function bodies, 4%, as `bone contracts --stats` measures them.

#listing([`bone contracts bank`, first module.], ```text
module bank.account

public enum State {
    active,
    frozen,
}

public record Account {
    balance: Int64,
    state: State,
}

/// True when the account may pay out amount.
public function can_withdraw(account: Account, amount: Int64) -> Bool
effects { pure }

/// Takes amount out of an active account that holds enough.
public function withdraw(account: inout Account, amount: Int64) -> ()
effects { pure }
requires {
    amount > 0
    can_withdraw(account, amount)
}
ensures {
    account.balance == old(account.balance) - amount
    account.state == old(account.state)
}
```) <contracts-view>

If a later version adds the precondition `amount <= 1_000` to `withdraw`, `bone diff` reports the change as a contract delta, not as changed lines. It also runs the two versions (@bone-diff): the body honors the new contract, and a call that the old version accepted is one the new one refuses:

#listing([`bone diff bank bank-new`.], ```text
changed public function bank.account::withdraw
  requires added: amount <= 1_000
  contract: guarantees less / demands more (may break callers)
  contract honored: on 83 inputs (1 from the tests)
  behavior: differs on 6 of 89 inputs (1 from the tests); 6 refused by the new version
    with: account = Account { balance = 1001, state = State.active }, amount = 1001
    was: returned (); account = Account { balance = 0, state = State.active }
    now: refused: its requires does not hold

summary
  contracts: 0 compatible, 1 may break callers, 0 unknown
  honored: 1 function honors its contract
  behavior: 1 function differs, 1 same, 1 not compared
```)

= Source text and syntax

== Files <files>

A source file is UTF-8 text with the extension `.bone`. It begins with a `module` line, followed by `use` lines, followed by declarations in any order. The order of declarations has no meaning; the formatter keeps the author's order. @main-file is a typical file.

== Lexical rules <lexical>

- *Identifiers* are ASCII: a letter or `_`, then letters, digits and `_`. Non-ASCII characters are allowed only in text literals and comments. By convention types and capabilities use `UpperCamelCase`; functions, fields, variants, modules and effect names use `snake_case`. The convention is not enforced.
- *Keywords* are reserved: `module use public private record enum type distinct refined where capability trait implementation for function borrow inout test effects requires ensures fails when is pure require panic unreachable fail try recover let var return if else match with true false loop while invariant decreases break continue`. The words `result`, `old`, `Self`, `authority`, `derives_from` and `from` have special meaning only in the positions described below.
- *Contextual words.* `in`, `all`, `any`, `count` and `sum` are not reserved. They are read specially only in the header of a `for` loop (`for x in`) and of a quantifier (`all x in`, `all (k, v) in`, …, @quantifiers); everywhere else they are ordinary identifiers, so a variable may be named `count` or `sum`.
- *Integer literals* are decimal and may use `_` between digits: `1_000_000`. A literal must fit in `Int64`.
- *Hexadecimal literals* are `0x` followed by one or more digits `0`–`9`, `a`–`f`, `A`–`F`, with `_` between digits: `0x7f`, `0xFFFF_FFFF`. The value MUST fit in `Int64`, with the same allowance for `-` before the smallest value as a decimal literal. `0x` with no digit, a digit outside the base, or `_` not between digits is `BONE-LEX-004`. A hexadecimal literal is an `Int64` literal everywhere, including patterns; `bone fmt` keeps its spelling. Decided by the owner on 2026-12-14.
- *Text literals* are written in double quotes, on one line. Braces in a text literal are ordinary characters. A line break or the end of the file before the closing quote is `BONE-LEX-002`.
- *Escapes.* In text and character literals, `\n`, `\r` and `\t` are a line feed, a carriage return and a tab; `\\`, `\"` and `\'` are the character after the backslash; and `\u{h}`, where `h` is one to six hexadecimal digits in either case, is the character with code point `h`. The code point MUST be a Unicode scalar value: at most `0x10FFFF` and outside `0xD800`–`0xDFFF`. `\u` without braces, with no digit, more than six digits or a character other than a hexadecimal digit, or with a value that is not a scalar value, is `BONE-LEX-006`. `\'` is accepted in a text literal and `\"` in a character literal, so one table serves both. Any other character after `\` is `BONE-LEX-003`; there is no `\0`, `\b`, `\f`, `\x` or octal escape (write `\u{0}`, `\u{8}`, `\u{C}`). In a text literal `\u{h}` stands for the UTF-8 encoding of the character, so `"\u{E9}"` and `"é"` are the same text, and `"\u{0}"` is a text of one character. Every literal's bytes, as written in the file, MUST be well-formed UTF-8 (`BONE-LEX-007`), so every text a literal denotes is valid UTF-8; texts from the host keep their byte-wise rules (@text). Decided by the owner on 2026-12-15.
- *Character literals* are one character, or one escape, in single quotes: `'a'`, `'"'`, `'\''`, `'\n'`, `'é'`, `'\u{1F600}'`. A character literal is an `Int64` literal whose value is the character's code point, and it may stand wherever an integer literal may, including patterns, the bounds of ranges and after the `-` of a negative literal pattern: `'a'` is 97, `'é'` is 233 and `'\u{1F600}'` is 128512. A character is one Unicode scalar value, so `é` written as `e` followed by a combining accent is two characters. An empty literal, more than one character, a `'` that is not escaped, a line break or the end of the file before the closing quote is `BONE-LEX-005`. For a character below 128 the code point is also its UTF-8 byte, so `bytes[i] == '{'` compares a byte; a character literal of 128 or more as an element of a bytes literal is `BONE-TYPE-041`, since its code point is not the byte the reader sees (write `to_bytes("é")`). Comparing or matching a character literal with a `Text` is the usual type error (`BONE-TYPE-002`, `BONE-MATCH-001`), whose message says that the literal is a code point. There is no `Char` type (@text). Decided by the owner on 2026-12-15.
- *Raw text literals* are Bone's literal for text with quotes, backslashes or several lines, as in C++: `R"(…)"`, or `R"delim(…)delim"` with a delimiter of up to 16 characters, each printable ASCII other than a space, `(`, `)` and `\`. `R` directly followed by `"` begins one; anywhere else `R` is an ordinary identifier, so `R + 1` and `R ("x")` are names, and in `fooR"x"` the identifier `fooR` is followed by a text literal. The value is every byte between the `(` and the first `)` that is followed by the delimiter and `"`, verbatim: there are no escapes, so `R"({"a": "\n"})"` holds a backslash and an `n`, and no indentation is stripped. The literal may span lines; each line break in it, a CR LF pair or a CR in the file, reads as a line feed, so the value does not depend on the file's line endings, and there is no line feed at either end that is not written between the parentheses. Its bytes MUST be well-formed UTF-8 (`BONE-LEX-007`). A delimiter that is too long or holds another character, a missing `(`, or the end of the file before the closing `)`, delimiter and `"`, is `BONE-LEX-002`. A raw text literal stands wherever a quoted text literal may: in an expression, as a test label, and as a pattern, where it matches the text it holds, so `R"(\n)"` and `"\\n"` are one pattern. Only the argument of an annotation, which is read as written, MUST be a quoted text (`BONE-PARSE-001`). Decided by the owner on 2026-12-15.
- *Comments* are `// …` to the end of the line and `/* … */`, which nests. A `///` comment directly above a declaration is its documentation; it travels with the declaration in the contract view, in patches and in merges.
- *NUL.* A NUL byte anywhere in a source file, in a literal or a comment as well, is `BONE-LEX-001` at its position, and the only error reported in that literal or comment; a text that holds one is written `"\u{0}"`. Decided by the owner on 2026-12-20.
- *Comments are UTF-8.* A comment's bytes, a documentation comment's as well, MUST be well-formed UTF-8. When they are not, the first byte that is not part of a well-formed sequence is `BONE-LEX-001` at its position, and the only error reported in that comment; in a comment that also holds a NUL byte, the NUL byte is reported. Decided by the owner on 2026-12-21.
- Statements are separated by newlines: a statement that begins on the line where the one before it ends is `BONE-PARSE-001`, so `{ let x = 1 return x }` is rejected and `{ return x }` is not. There are no semicolons, and a comma does not separate statements. A newline ends an expression before `(`, `[` and `{`: the `(` of a call, the `[` of an index and the `{` of a record literal MUST be on the same line as what they follow, and a `(`, `[` or `{` that begins a line never continues the expression before it. At the start of a statement it begins a parenthesized expression or tuple, a list literal or a block, so a block may end with `(low, high)` on a line of its own and a block statement may follow any statement. The same holds in patterns for the `(` of a variant pattern and the `{` of a record pattern. Spaces, tabs and indentation never matter. Decided by the owner on 2026-12-15.

== Canonical form <canonical>

`bone fmt` produces the one canonical spelling of a file: four-space indentation, one level for each earlier line that opened a bracket still open, so that `totals([` or `decide(Claim {` indents what follows once and its closing line returns to the opening line's indentation. A line that begins by closing a bracket counts as the line that opened it, for the brackets it opens too, so in `h(if c {` … `} else {` … `})` both arms are indented once. A line that continues an expression or a signature, because it begins with a binary operator (`&&`, `==`, `+`, `->`, `|`, …) or the line before it ends with one, is indented one level more, and what its brackets enclose is indented from it; inside a bracket whose contents begin on the line that opened it, as in `totals(a + b` above `+ c)`, the bracket's level is enough. A unary `-` or `!` begins no continuation. So in a multi-line signature `-> List<U>` is indented once, while the `effects`, `requires`, `ensures` and `fails` clauses and the `{` of the body, each a line of its own, stay at the level of the declaration. It normalizes spacing around operators and delimiters; a quantifier's header is spaced as a `for` loop's, `all (k, v) in m` like `for (k, v) in m`, while `all(k)` stays a call; a test's label is followed by a space, so a parenthesized body, `test "sum" (1 + 1) == 2`, is set off from it as a parameter is, `test "x" (root: capability Authority) true`, decided by the owner on 2026-12-23; writes LF line endings and one final newline, and collapses runs of blank lines. It keeps tokens, comments, declaration order and deliberate line breaks, except that it sorts the names of a grouped import (@imports), and it never rewrites a file that does not parse. It keeps the spelling of every literal: `'a'`, `97` and `0x61` stay as written, and so do escapes. It never changes the bytes of a raw text literal (@lexical): the lines inside one are neither indented nor stripped of trailing spaces, whatever the code around it does. `bone fmt --check` reports files that are not canonical; `--stdout` prints one formatted file. Canonical text is what declaration fingerprints are computed from (Chapter 11), so formatting never changes a fingerprint. A list is _multi-line_ when a line break separates its last item from its closing delimiter. A multi-line list ends with exactly one trailing comma, directly after its last item and before any comment; any other list has none, and an empty list never has one. The rule applies to the fields of records, the variants and payload fields of enums, parameters, arguments, the fields of record literals and record patterns, tuple expressions, types and patterns, variant sub-patterns, type parameters and type arguments, and the elements and entries of list and map literals. Effect rows, contract conditions, `fails` lines and `match` and `recover` arms are left as written, since there a comma is an alternative to a newline. `bone fmt` adds and removes commas by this rule; it never moves line breaks.

== Declarations

A file declares any of the following, each optionally preceded by `public` or `private` (the default) and by annotations:

#spec-table(
  (1fr, 2.4fr),
  ([Declaration], [Purpose]),
  (
    ([`record`], [A nominal product type (@records).]),
    ([`enum`], [A nominal sum type with payloads (@enums).]),
    ([`type … = distinct …`], [A new type with the representation of another (@distinct).]),
    ([`type … = refined … where …`], [A type whose values satisfy a predicate (@refined).]),
    ([`trait`, `implementation`], [Operations on data, with static dispatch (@traits).]),
    ([`capability`], [A source of authority and its operations, an interface or an implementation of one, with dynamic dispatch (@capabilities).]),
    ([`function`], [A function with its signature, effects and contract.]),
    ([`test`], [A named Boolean check run by `bone test` (@tests).]),
  ),
)

Two annotations are available to programs: `@entry` marks the application entry point (@entry), and `@stable("token")` gives a public declaration an identity that survives renaming and moving (@identity). A third, `@intrinsic("name")`, marks the built-in types and bodiless functions of the prelude and is reserved to it (@prelude).

== Functions and calls <functions>

A function declaration gives its name, optional type parameters, parameters with their types and modes, a result type, and then its clauses in this order, each at most once: `authority`, `effects`, `requires`, `ensures`, `fails` (Chapter 7). The body follows. A function whose result type is `()` may omit `return`, and in it a bare `return` means `return ()`; in any other function, and in a lambda whose result type is not `()`, a bare `return` is `BONE-TYPE-004`. The value of `return` begins on the line of `return`, so a `return` at the end of a line, or before `}`, is bare. Otherwise the body's last expression or a `return` gives the result. Decided by the owner on 2026-12-15.

#listing([Positional and named arguments.], ```bone
module shapes

public record Size {
    width: Int64,
    height: Int64,
}

public function area(width: Int64, height: Int64) -> Int64
effects { pure }
requires { width >= 0 && height >= 0 }
{
    return width * height
}

public function square(side: Int64) -> Int64 effects { pure } {
    return area(width = side, height = side)
}

public function size_area(size: Size) -> Int64 effects { pure } {
    return area(size.width, size.height)
}
```)

Arguments are positional or named. Named arguments MUST be written in declaration order, so that the written order is the evaluation order (`BONE-TYPE-030` otherwise). The rule applies to calls of functions, capability operations and trait methods and to enum variant payloads.

*Method calls.* `value.name(arguments)` calls a trait method on `value` (@traits); a method whose receiver is `inout` is called as `inout value.name(arguments)` (@mutation). A function's name is one identifier; there are no declarations of the form `function Type.name`.

== Expressions and statements <expressions>

`if`, `match` and blocks are expressions; a block's value is its last expression. Assignment, loops and the defensive statements are statements.

#spec-table(
  (1fr, 2.4fr),
  ([Form], [Meaning]),
  (
    ([`let x = e`, `let x: T = e`, `let (a, b) = e`, `let p = e else { … }`], [Immutable binding, or destructuring, with a block that leaves when the value does not match (@destructuring).]),
    ([`var x = e`, `var x: T = e`], [Mutable local (@bindings).]),
    ([`p = e`, `p += e` (`-=`, `*=`, `/=`, `%=`)], [Assignment to a place: a `var` local or `inout` parameter, or a path of fields, tuple elements and indexes rooted in one (@mutation). Compound assignment is checked `Int64` arithmetic; `+=` also appends to a `Text` or a list.]),
    ([`if c { … } else { … }`], [Expression; without `else`, or where its value is not used, it is a statement (see below).]),
    ([`match e { pattern => e … }`], [Exhaustive match (@patterns).]),
    ([`e is pattern`], [Whether a value matches a pattern, as a `Bool` (@patterns).]),
    ([`while c { … }`, `loop { … }`], [Loops, with optional `invariant` and `decreases` clauses (@loops); `break` and `continue` apply to the innermost loop.]),
    ([`for x in xs { … }`, `for (k, v) in m { … }`, `for i in a .. b { … }`], [A loop over a list, a map or a range, which always ends (@for).]),
    ([`xs[i]`, `m[k]`], [Indexing a list by position or a map by key (@lists, @maps); also a place.]),
    ([`[a, b]`, `[k: v]`, `[]`, `[:]`], [List and map literals (@literals).]),
    ([`all x in s { c }`, `any`, `count`, `sum`], [Quantifiers over a list, a map or a range (@quantifiers).]),
    ([`return e`, `return`], [Ends the function with a result; bare in a function that returns `()`.]),
    ([`panic "message"`, `require c else { … }`, `unreachable`], [Defensive stops (@defects).]),
    ([`fail e`, `try f(…)`, `try f(…) recover { pattern => e … }`], [Raising, propagating and recovering from a failure (Chapter 7).]),
  ),
)

*Statement position.* An expression is in _statement position_ when nothing uses its value:

- a statement of a block that is not the block's last expression, and the last expression of a block whose value is not used: the body of a `while`, `loop` or `for`, the block of an `if` without `else`, the body of a function or lambda whose result type is `()`, and a block in statement position;
- the branches of an `if` with `else`, the arms of a `match`, and the arms of a `recover`, when the `if`, `match` or `try` is itself in statement position.

A block, `if`, `match` or `try … recover` in statement position has type `()` (`never` when none of its branches completes), and its branches need not have one type.

*Dropped values.* The value of an expression in statement position is dropped. A value of type `()` is dropped silently. Any other value may be dropped only when the expression is a call --- of a function, an operation, a method or a function value, with or without `try` --- that can change something besides producing its value: it passes an `inout` argument or receiver, or its effect row is not empty, counting `panic`, `diverge`, `fails<E>` and an effect-row parameter. So `advance(inout p)`, `inout seen.insert(key)` and `try parse(text)` may stand alone. Any other expression in statement position whose type is not `()` is `BONE-TYPE-043`: a comparison (`x == 1`, where `x = 1` was meant), a name, a literal, a field, an operator, a record update, a lambda, or a call of a pure function without `inout` arguments, which computes a value and throws it away. To drop such a value deliberately, bind it to `_`: `let _ = width(span)`. Decided by the owner on 2026-12-15.

Operators, from loosest to tightest binding: `..`, which only separates the bounds of a range in a `for` loop, a quantifier or a pattern, and `..=`, which only separates the bounds of a closed range pattern (@patterns), so `0 .. length(xs) - 1` needs no parentheses; `||`; `&&`; the comparisons `== != < <= > >=` and the variant test `is`, which do not chain (`is` beside another comparison, as in `a is p == b` or `a < b is true`, is `BONE-PARSE-001`; add parentheses); `+ -`; `* / %`; unary `!` and `-`; then the postfix forms: calls, field access `.name` and `.0`, indexing `[e]` and record update `with { … }` (@record-update), so `result == old(order) with { total = 0 }` compares `result` with the updated record. `&&` and `||` evaluate their right operand only when needed. Arithmetic is on `Int64` and is checked: overflow, division by zero and remainder by zero are runtime errors. Every result outside the range of `Int64`, whatever the operator (including `-` of the smallest `Int64` and the smallest `Int64` divided by or taken the remainder of by `-1`), stops with `BONE-RUNTIME-INTEGER-OVERFLOW` and the message `checked Int64 arithmetic overflow`; a zero divisor for `/` or `%` stops with `BONE-RUNTIME-DIVISION-BY-ZERO` and the message `integer division by zero`. `+` also joins two texts (@text) and two lists of one type (@lists). `<`, `<=`, `>` and `>=` apply to `Int64` and `Text`; `==` and `!=` apply to every type with structural equality (@equality).

*Integers.* Besides the operators, the prelude has these functions on `Int64`. The bit operations act on the 64-bit two's complement pattern of their operands and never overflow; they are intrinsics, one machine operation each in WebAssembly.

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
    ([`abs(value) -> Int64`], [`value` without its sign. `abs` of the least `Int64` stops with `BONE-RUNTIME-INTEGER-OVERFLOW`, as its negation does, located at the call (@runtime-errors).]),
    ([`clamp(value, low, high) -> Int64`], [`value` limited to `low .. high` inclusive. Requires `low <= high`.]),
  ),
)

A shift amount outside `0 .. 64` is a precondition violation at the call, in every back end. Decided by the owner on 2026-12-15.

== `for` loops <for>

A `for` loop visits the elements of a finite source, one per iteration:

- `for pattern in xs { … }` visits the elements of a list in order.
- `for (key, value) in m { … }` visits the entries of a map in insertion order (@maps).
- `for i in a .. b { … }` visits the `Int64` values from `a` up to but not including `b`; it visits nothing when `a >= b`.
- `for byte in bytes { … }` visits the bytes of a `Bytes` value (@bytes) in order, each an `Int64` from 0 to 255. Decided by the owner on 2026-12-15.

The header gives a pattern for each element: `_`, a name, a tuple pattern in parentheses whose parts are any patterns (@patterns), or a variant with its payload. The pattern MUST be irrefutable for the element's type (`BONE-MATCH-004`): a `for` loop does not skip elements, so filter with `if` or `match` in the body. The source's type decides what the pattern is matched against, never the shape of the header. For a list it is the element, for bytes the byte, an `Int64`, for a range the `Int64`, and for a map the entry, which is matched as the pair `(key, value)`. A map is therefore named by a tuple pattern of two parts (`BONE-TYPE-037` otherwise), and a list of pairs by a pattern for one pair. `for (k, v) in m` names a map's keys and values. `for (name, count) in pairs` destructures each `(Text, Int64)` of a list. The parts may themselves be patterns: `for (key, (low, high)) in bounds` over a `Map<Text, (Int64, Int64)>`, and `for (index, Cell { row, column }) in cells` over a `List<(Int64, Cell)>`. A record pattern at the top of the header is not accepted (`BONE-PARSE-030`): write a name and destructure it with `let` in the body. Quantifiers (@quantifiers) take the same headers under the same rules. Any other source after `in` --- an integer, a text, a tuple, an `Option`, a function, a capability --- is `BONE-TYPE-037`; a malformed header is `BONE-PARSE-030`. Decided by the owner on 2026-12-14.

- The source, and both bounds of a range, are evaluated exactly once, before the first iteration. Changing the variable the source came from inside the body does not change what the loop visits.
- The loop variables are fresh immutable bindings in each iteration; assigning to one is `BONE-TYPE-025`. They are not visible after the loop.
- `break` and `continue` apply to the innermost loop, as in `while`, and each MUST be the last statement of its block. `return`, `fail` and `try` work inside the body as anywhere else.
- `for` is a statement. Its body is a block of type `()` (its last expression is in statement position, @expressions), and a `for` cannot appear where an expression is expected, including in a contract or refinement predicate (`BONE-PARSE-011`, or inside a block there one of the statements the parser rejects in a predicate, @purity). Quantifiers (@quantifiers) are the expression form.
- `a .. b` exists only in the header of a `for` loop and of a quantifier. It is not a value: it cannot be bound, passed or returned (`BONE-PARSE-011`).

#listing([`for` over a list, a map and a range; `continue`; the source is evaluated once.], ```bone
module tally

function first_negative(values: List<Int64>) -> Option<Int64> effects { pure } {
    for value in values {
        if value < 0 { return Option.some(value) }
    }
    return Option.none
}

function total_stock(stock: Map<Text, Int64>) -> Int64 effects { pure } {
    var total = 0
    for (_, count) in stock {
        total += count
    }
    return total
}

function even_squares(limit: Int64) -> List<Int64> effects { pure } {
    var found: List<Int64> = []
    for i in 0 .. limit {
        if i % 2 == 1 { continue }
        found += [i * i]
    }
    return found
}

test "for loops" {
    var xs = [1, 2, 3]
    for x in xs {
        xs += [x]
    }
    let doubled = xs == [1, 2, 3, 1, 2, 3]
    let found = first_negative([4, -2, -7]) == Option.some(-2)
    doubled && found && total_stock(["a": 2, "b": 5]) == 7 && even_squares(5) == [0, 4, 16]
}
```)

=== Why a `for` loop cannot run forever

A `for` loop needs no `decreases` clause and does not make its function `diverge` (@loops). The exemption rests on its form, and the compiler enforces every rule it depends on:

- What is iterated is a finite value: a list, bytes, a map, or a range between two `Int64` values. There is no other source; in particular a `for` loop cannot iterate a function, a capability, or anything produced step by step.
- The source is evaluated exactly once, before the first iteration. Nothing the body does --- assigning to the variable it came from, appending to it, calling a function --- can add to what remains to be visited.
- The names the header binds are immutable bindings. The body cannot assign to them, so it cannot move a range backward or revisit an element.
- The number of iterations is therefore fixed on entry: the length of the list, bytes or map, or `b - a` for a range when `a < b`, otherwise zero.

What the body does is tracked as everywhere else: a `while` loop inside a `for` loop still needs `decreases` or `diverge` (`BONE-CONTRACT-006`), and a call to a function that may not terminate still requires `diverge`. So a function whose only loops are `for` loops, and which calls nothing that diverges, terminates, and its effect row may say so. A recursive function needs a measure or `diverge` in the same way (@recursion). A later feature that broke one of the rules above, such as an iterator protocol, would not get the exemption.

#status-table((
  ([Files, modules, lexical rules, keywords, comments, doc comments, digit separators], [Implemented]),
  ([ASCII-only identifiers], [Implemented (the lexer rejects non-ASCII bytes outside literals and comments)]),
  ([Character literals; the escapes `\'` and `\u{h}`; well-formed UTF-8 in literals], [Implemented]),
  ([Raw text literals, `R"(…)"`, kept verbatim by `bone fmt`], [Implemented]),
  ([`bone fmt` canonical spacing, indentation and line endings], [Implemented]),
  ([Trailing-comma rule], [Implemented]),
  ([Expressions, statements and operators above], [Implemented]),
  ([Contextual `in`, `all`, `any`, `count`, `sum`], [Implemented]),
  ([`for` over lists, bytes, maps and ranges; `..`; `break` and `continue` in `for`], [Implemented]),
  ([Patterns in `for` and quantifier headers], [Implemented]),
  ([Named arguments in declaration order only], [Implemented]),
  ([Bare `return` in a function that returns `()`], [Implemented]),
  ([Dropped values in statement position; `BONE-TYPE-043`], [Implemented]),
  ([A newline before `(`, `[` and `{` ends an expression], [Implemented]),
))

= Types and data

== Primitive types

#spec-table(
  (0.8fr, 2.6fr),
  ([Type], [Values and operations]),
  (
    ([`Int64`], [Signed 64-bit integers. Arithmetic is checked; overflow is a runtime error, never a wrap. This is the only integer type.]),
    ([`Bool`], [`true` and `false`, with `!`, `&&`, `||`.]),
    ([`Text`], [Immutable Unicode text, encoded in UTF-8, with joining, ordering, length and conversion to and from `Int64` (@text).]),
    ([`()`], [The unit type, with the single value `()`.]),
    ([never], [The type of expressions that do not complete: `return`, `panic`, a `require` fallback, a `match` with no arms. It has no values and no source spelling.]),
  ),
)

== Text <text>

A text is a value: an immutable sequence of Unicode characters encoded in UTF-8.

- `a + b` joins two texts. `p += e` appends to a text held in a `var` local or an `inout` parameter, or in a field, element or entry of one.
- `==` and `!=` compare texts exactly; `<`, `<=`, `>` and `>=` order them by Unicode code point.
- `length(text)` is the number of Unicode scalar values (characters), not the number of bytes: `length("héllo")` is 5.
- `to_text(n)` writes an `Int64` in decimal, with a leading `-` when it is negative. `to_int(text)` returns `Option<Int64>`: `Option.some` of the value when the text is an optional `-` followed by one or more ASCII digits and nothing else, and the value fits in `Int64`; otherwise `Option.none`. There is no leading `+`, no space and no other base.

Text from the host is not validated. Every text operation is defined on the bytes, so a text that is not valid UTF-8 has defined behavior: equality and ordering compare bytes (for valid UTF-8 that is code point order), `length` counts the bytes that are not UTF-8 continuation bytes (`10xxxxxx`), and `+` joins the bytes.

Building a text piece by piece with `+=` takes time in proportion to the bytes added; writing `text = text + more` builds a new text each time.

#listing([Text operations.], ```bone
module greetings

function label(name: Text, count: Int64) -> Text effects { pure } {
    var text = "hello, " + name
    text += " (" + to_text(count) + ")"
    return text
}

function parsed_or_zero(input: Text) -> Int64 effects { pure } {
    return match to_int(input) {
        some(value) => value
        none => 0
    }
}

test "text operations" {
    let joined = label("Ada", 3) == "hello, Ada (3)"
    let counted = length("héllo") == 5 && "apple" < "pear"
    joined && counted && parsed_or_zero("-42") == -42 && parsed_or_zero("4x") == 0
}
```)

*Positions in a text are byte offsets.* `byte_length(text)` is the number of bytes in the UTF-8 encoding, and every function below that takes or returns a position counts it in bytes from 0. An offset `p` is a _boundary_ of `text` when `0 <= p <= byte_length(text)` and `p` is 0, `p` is `byte_length(text)`, or the byte at `p` is not a continuation byte (`10xxxxxx`). The _character_ at a boundary `p < byte_length(text)` is the bytes from `p` up to the next boundary. Every definition is on the bytes, so a text that is not valid UTF-8 has defined behavior; for valid UTF-8 a boundary is exactly a position between two Unicode scalar values, and a character is one scalar value. Decided by the owner on 2026-12-14.

#spec-table(
  (1.7fr, 2.4fr),
  ([Function], [Result]),
  (
    ([`byte_length(text) -> Int64`], [The number of bytes. Constant time.]),
    ([`is_boundary(text, offset) -> Bool`], [Whether `offset` is a boundary.]),
    ([`slice(text, start, end) -> Text`], [The bytes from `start` up to, not including, `end`. Requires `start <= end` and both boundaries. Time in proportion to `end - start`.]),
    ([`find(text, needle) -> Option<Int64>` \ `find_from(text, needle, start)`], [The least boundary `p >= start` (0 for `find`) such that the bytes of `needle` occur at `p` and `p + byte_length(needle)` is a boundary; `Option.none` when there is none. An empty needle is found at `start`. `find_from` requires `start` to be a boundary. Time at most in proportion to `(byte_length(text) - start) * byte_length(needle)`.]),
    ([`matches_at(text, offset, needle) -> Bool`], [Whether the bytes of `needle` occur at `offset`. Requires `0 <= offset <= byte_length(text)`; false when `needle` runs past the end. Time in proportion to `byte_length(needle)`.]),
    ([`contains`, `starts_with`, `ends_with` \ `(text, other) -> Bool`], [`find(text, other)` is some; `other` occurs at 0; `other` occurs at `byte_length(text) - byte_length(other)`.]),
    ([`split(text, separator) -> List<Text>`], [The pieces between the non-overlapping occurrences of `separator`, found from left to right: `split("a,,b", ",")` is `["a", "", "b"]` and `split("", ",")` is `[""]`. Requires a non-empty separator.]),
    ([`join(parts: List<Text>, separator) -> Text`], [The parts with `separator` between each two. `join([], ",")` is `""`.]),
    ([`trim(text) -> Text`], [`text` without the spaces, tabs, line feeds and carriage returns at either end. Other whitespace is kept. In a text that is not valid UTF-8, a space directly before a continuation byte is kept, so the result starts on a boundary.]),
    ([`replace(text, target, replacement) -> Text`], [`text` with each non-overlapping occurrence of `target`, found from left to right as by `find_from`, replaced by `replacement`. Requires a non-empty `target`.]),
    ([`code_point_at(text, offset) -> Int64`], [The scalar value the character at `offset` encodes, or 65533 (U+FFFD) when its bytes are not the shortest UTF-8 encoding of a scalar value. Requires a boundary before the end.]),
    ([`next_boundary(text, offset) -> Int64`], [The offset after the character at `offset`. Requires a boundary before the end.]),
    ([`code_points(text) -> List<Int64>`], [`code_point_at` of every character, in order. Its length is `length(text)`.]),
    ([`code_point_text(value) -> Text`], [The text of the one scalar value `value`. Requires `0 <= value <= 0x10FFFF` and `value` outside `0xD800 .. 0xDFFF`.]),
    ([`pad_start(text, width, fill) -> Text`], [`text` preceded by copies of the one character `fill` up to `width` characters; `text` when it is that long already. `pad_start(to_text_base(233, 16), 4, "0")` is `"00e9"`. Requires `length(fill) == 1`.]),
    ([`ascii_upper(text) -> Text`], [`text` with `a`–`z` replaced by `A`–`Z`; other characters, including other letters, unchanged. `ascii_upper(to_text_base(255, 16))` is `"FF"`.]),
    ([`to_text_base(value, base) -> Text` \ `to_int_base(text, base) -> Option<Int64>`], [`value` in base 2 to 36 with digits `0`–`9`, `a`–`z` and a leading `-` when negative; and its inverse, which accepts either case of letter, rejects a `+`, a prefix, `_` and an empty digit string, and is `Option.none` outside `Int64`. Both require `2 <= base <= 36`.]),
  ),
)

`length(text)` counts characters and takes time in proportion to the bytes. A program that walks a text by position uses `byte_length` and byte offsets, which are constant time to compare and to step over ASCII.

*Preconditions of the prelude.* A violated `requires` of a prelude function, or of an operation of a prelude capability or of an implementation of one, stops the program with `BONE-RUNTIME-REQUIRE-VIOLATION` located at the call that entered the prelude, not at the clause, since the clause is not in the program's source; this is the rule for every runtime error in the prelude (@runtime-errors). No prelude function written in Bone violates another prelude function's precondition, so a violation is always the program's. Decided by the owner on 2026-12-14.

There is no `Char` type: a character is a `Text`, and a code point an `Int64`, written as a character literal, `'é'` (@lexical). There is no `for` over a text; iterate `to_bytes(text)` for its bytes, `code_points(text)` for its scalar values, or the offsets from `0` with `next_boundary`. Graphemes and interpolation are listed under Later (Chapter 12).

== Bytes <bytes>

`Bytes` is an immutable sequence of bytes. It is a type of the prelude, like `List`, and is not generic. A byte is an `Int64` from 0 to 255; there is no `Byte` type. Decided by the owner on 2026-12-14.

- A list literal where `Bytes` is expected is a bytes literal: `let header: Bytes = [0x00, 0x61, 0x73, 0x6d]`. `[]` is the empty bytes. Every element MUST be an `Int64`; an element that is a constant outside 0 to 255, or a character literal of 128 or more (@lexical), is `BONE-TYPE-041`, and any other element outside that range stops the program with `BONE-RUNTIME-BYTE-OUT-OF-RANGE` and the message `N is not a byte (0 to 255)`, located at the element. The elements are evaluated from left to right, and each is checked when it has been evaluated.
- `bytes[i]` is the byte at position `i` as an `Int64`, in constant time. An index outside `0 .. length(bytes) - 1` stops with `BONE-RUNTIME-INDEX-OUT-OF-RANGE` and the message `index N is out of range for bytes of length M`. `bytes[i]` is not a place: assigning to it is `BONE-TYPE-025`.
- `length(bytes)` is the number of bytes, in constant time; `get(bytes, i)` is `Option.some` of the byte or `Option.none`.
- `a + b` joins two byte strings. `p += e` appends to bytes held in a place (@mutation), in amortized constant time per byte added, under the same rules as text (@collection-values). `p += [e1, e2]` appends the elements without building the literal first, checking each as above; every element is checked before any is appended. A list literal beside a `Bytes` operand of `+`, `==` or `!=` is a bytes literal, as it is on the right of `+=`: `out + [0x0a]`.
- `slice(bytes, start, end)` and `find_from(bytes, needle, start)` and `find(bytes, needle)` are as for text without the boundary conditions; `slice` requires `0 <= start <= end <= length(bytes)` and `find_from` requires `0 <= start <= length(bytes)`.
- `==` and `!=` compare the bytes; `<`, `<=`, `>` and `>=` order them bytewise, the shorter first when one is a prefix of the other.
- `to_bytes(text) -> Bytes` is the UTF-8 encoding of the text, in constant time. `to_text(bytes) -> Option<Text>` is `Option.some` of the text when the bytes are well-formed UTF-8 (shortest encodings of scalar values, no surrogates, nothing above U+10FFFF), and `Option.none` otherwise; it takes time in proportion to the bytes. So `to_text(to_bytes(t))` is `Option.some(t)` for every valid `t`, and `Option.none` for a text from the host that is not valid UTF-8.

`for byte in bytes { … }` and the quantifiers visit the bytes in order, each an `Int64` (@for). There is no indexed form: a loop that needs positions goes over `0 .. length(bytes)`. Decided by the owner on 2026-12-15. There are no bytes patterns. A bytes value is written, in diagnostics and as a program argument (@entry), as a literal of two-digit hexadecimal bytes, `[0x00, 0x61]`.

#listing([Bytes and byte offsets: counting the identifiers in a source text.], ```bone
module words

function is_letter(byte: Int64) -> Bool effects { pure } {
    return (byte >= 0x61 && byte <= 0x7a) || (byte >= 0x41 && byte <= 0x5a) || byte == 0x5f
}

function identifiers(text: Text) -> List<Text> effects { pure } {
    let source = to_bytes(text)
    var found: List<Text> = []
    var position = 0
    while position < length(source)
    decreases { length(source) - position } {
        let start = position
        while position < length(source) && is_letter(source[position])
        decreases { length(source) - position } {
            position += 1
        }
        if position > start {
            found += [slice(text, start, position)]
        } else {
            position += 1
        }
    }
    return found
}

test "identifiers and bytes" {
    var out: Bytes = [0x00, 0x61, 0x73, 0x6d]
    out += [0x01, 0x00, 0x00, 0x00]
    let words = identifiers("let é = to_text(n)") == ["let", "to_text", "n"]
    let invalid: Bytes = [0xff]
    words && length(out) == 8 && out[1] == 0x61 && to_text(invalid) == Option.none
}
```)

== Records <records>

A record is a nominal product type with named fields. It is constructed with every field given, by name; `Point { x, y }` is shorthand for `Point { x = x, y = y }`. The `{` is on the line of the type name (@lexical). Fields are read with `.`. Records are values: copying a record copies its contents, and two records are equal when their fields are equal.

The fields of a record literal may be written in any order. Their values are evaluated in the order they are written, whatever order the record declares, and a field written as its name alone is evaluated where it is written: in `Entry { text = take(inout rest), rest }`, `rest` is read after the call has changed it. The record itself is the same whichever order the literal uses. Decided by the owner on 2026-12-21.

=== Record update <record-update>

`order with { status = Status.settled, total = 0 }` is a new record equal to `order` except in the fields it names. It is an expression and may appear wherever one may, including contracts: `ensures { result == old(order) with { status = Status.settled } }` says that a function changes the status and nothing else. Decided by the owner on 2026-12-14, including that `with` applies directly to a distinct or refined type over a record.

- The left side is a value of a record type that holds no capability and no function, or of a distinct or refined type whose representation is a record type that holds no function (@distinct, @refined), or of a capability type (below); `BONE-TYPE-011` otherwise. A wrapper over a wrapper, such as a refined type over a distinct type over a record, is updated through its `.value`.
- *On a capability.* In the module that declares a capability `C`, `x with { f = e, … }` where `x` has type `capability C` builds a new `C` with the same source and the named data fields changed. The braces name data fields only: the source or an unknown name is `BONE-TYPE-013`. `x` is read, not moved, so it may be a `borrow` parameter or `Self`, and it can be used afterwards. The result has the sources of `x` (@mutation), so an operation that returns `Self with { … }` declares `derives_from Self`. In any other module the update is `BONE-AUTHORITY-002`, as a literal is (@capabilities). An update of a capability cannot fail, so `try` on one is `BONE-FAIL-002`. Decided by the owner on 2026-12-19.
- On a distinct or refined value the update changes the record it wraps, and the result has the same distinct or refined type: for `pair: OrderedPair`, `pair with { right = 9 }` is an `OrderedPair`. A refined type's predicate is checked on the new record, exactly as at its construction: if it does not hold, the program stops with `BONE-RUNTIME-REFINEMENT-VIOLATION`.
- *Validating update.* When the type names an error with `fails` (@refined), `try p with { … }` is an operation that can fail, exactly as `try` construction is: when the predicate is false it fails with that error, which the enclosing function declares with `fails<E>` (or has inferred) or handles with `recover`. With `account: Account` and `type Account = refined Ledger where self.balance >= 0 fails BankError.overdrawn`, `return try account with { balance = account.value.balance - amount }` fails with `BankError.overdrawn` instead of building a negative balance. Without `try` a false predicate remains a defect. `try` on an update of a plain record, a distinct type, or a refined type that names no error is `BONE-FAIL-002`. Decided by the owner on 2026-12-14.
- `try` covers the outermost operation of its operand only (@calling-try): in `try load(id) with { … }` it covers the update, so if `load` can fail it needs its own `try`, `try (try load(id)) with { … }` (`BONE-FAIL-001` otherwise). An update nested in another's braces is an operand of the outer one and needs its own `try` as well.
- A contract cannot use `try` (@purity). An update in a contract that builds an invalid refined value stops the program with `BONE-RUNTIME-REFINEMENT-VIOLATION`; it does not make the clause false.
- The braces name at least one field (`BONE-PARSE-001`), each a field of the record, at most once, with a value of the field's type (`BONE-TYPE-013`). `{ total }` is shorthand for `{ total = total }`, as in a record literal. The result has the type of the left side, including its type arguments.
- The left side is evaluated first, then the new values, in the order they are written, as in a record literal, then a refined type's predicate. The left side is used by value, like any operand, except a capability, which is read (above). The order of the new values was decided by the owner on 2026-12-21.
- `with` is postfix and binds like a call or field access, tighter than every binary and unary operator: `a with { x = 1 } == b` compares the updated record with `b`, and `a.inner with { x = 1 }` updates `a.inner`. Since `with` is a keyword, its braces are read as the update even where a record literal needs parentheses, such as an `if` condition. Updates nest: `a with { inner = a.inner with { x = 1 } }`.

A record MUST NOT contain itself, directly or through other records, tuples, distinct types or generic types that store their argument, since such a type has no finite values (`BONE-TYPE-031`). The same holds for an enum none of whose variants avoids containing it. Recursion through an enum that has another variant is allowed: `enum Chain { end, link(head: Int64, tail: Chain) }`, or a field `next: Option<Node>`. A field `children: List<Node>` is allowed as well, since the empty list is a finite value. Such values may nest as deep as the program builds them: the memory limit bounds how much data a run holds (@execution-limits), and their depth is bounded no further, so a value a hundred thousand levels deep is copied, compared, passed, returned, failed with and rendered like any other. Comparing, hashing and rendering them uses a work stack in memory, so depth costs memory, not stack; the one exception, a map key whose type nests maps keyed by itself, is listed with the limits of the data layer (@data-gaps).

== Enums <enums>

An enum is a nominal sum type: a closed list of variants, each with zero or more named payload fields. A variant is constructed as `Shape.circle(radius = 2)` or positionally as `Shape.circle(2)`; a payloadless variant is written `State.active`. An enum variant with a payload is not a value: it can only be called. `Shape.circle` without arguments is `BONE-TYPE-020`; wrap the call in a lambda, `function(radius: Int64) -> Shape { Shape.circle(radius) }`. A variant without a payload, `Shape.empty`, is a value of its enum. Decided by the owner on 2026-12-20. Matching an enum must cover every variant (@patterns).

#listing([Records, enums and matching.], ```bone
module geometry

public enum Shape {
    circle(radius: Int64),
    rectangle(width: Int64, height: Int64),
    empty,
}

public record Placed {
    shape: Shape,
    x: Int64,
    y: Int64,
}

public function rough_area(shape: Shape) -> Int64 effects { pure } {
    return match shape {
        circle(radius) => 3 * radius * radius
        rectangle(width, height) => width * height
        empty => 0
    }
}

public function origin_circle(radius: Int64) -> Placed effects { pure } {
    return Placed { shape = Shape.circle(radius = radius), x = 0, y = 0 }
}
```)

`shape is circle(_)` tests whether a value is a variant, so that a state precondition is one line instead of a `match`: `requires { order.status is pending }` (@patterns).

== Tuples

A tuple is a structural product of 2 to 16 elements: `(a, b)`, with type `(A, B)`. Elements are read with `.0`, `.1`, … up to `.15`. `()` is the unit value and `(e)` is grouping. Tuples have structural equality and may appear anywhere a type may, including public signatures.

#listing([Tuples.], ```bone
module pairs

public function split(value: Int64) -> (Int64, Bool) effects { pure } {
    return (value, value == 0)
}

public function first(pair: (Int64, Bool)) -> Int64 effects { pure } {
    return pair.0
}
```)

== Distinct types <distinct>

`type UserId = distinct Int64` declares a new nominal type with the representation of `Int64`. A `UserId` is constructed explicitly, `UserId(7)`, and is never implicitly converted to or from `Int64`. Distinct types may be generic: `type Id<T> = distinct Int64`.

The representation of a distinct or refined type holds no capability: one that is or holds a capability is `BONE-TYPE-024`, and so is a distinct or refined type whose representation is, through other distinct and refined types, itself. A construction takes exactly one positional argument of the representation's type (`BONE-TYPE-024`). A generic distinct or refined type is constructed with its type arguments written, `Id<Bool>(7)`; `Id(7)` is `BONE-TYPE-016`. Decided by the owner on 2026-12-20.

`id.value` reads the underlying value of a distinct or refined value: for a `UserId` it is the `Int64`. It is read-only. Assigning to it (`id.value = 8`) is `BONE-TYPE-025` and passing it as an `inout` argument is `BONE-OWNERSHIP-004`; to change the value, construct a new one. `UserId.value`, on the type name, is `BONE-TYPE-033`.

== Refined types <refined>

`type Percent = refined Int64 where self >= 0 && self <= 100` declares a type whose values are exactly the values of the representation that satisfy the predicate. `self` names the value. The predicate is pure (@purity) and MUST have type `Bool`.

Every construction `Percent(x)` evaluates the predicate; if it is false, the program stops with a refinement violation (`BONE-RUNTIME-REFINEMENT-VIOLATION`). Because the check happens at every construction, any `Percent` a function receives is known to satisfy it: a refined type is the most compact contract there is, stated once and checked everywhere.

*Validating construction.* A refined type may name an error after its predicate: `type Cents = refined Int64 where self >= 0 fails MoneyError.negative`. The error is an expression of an error type (Chapter 7) and may use `self`, as in `fails MoneyError.too_large(self)`; it is evaluated only when the predicate is false. Constructing such a type with `try`, `try Cents(input)`, is then a call that can fail: when the predicate is false it fails with that error, which the enclosing function declares with `fails<E>` (or has inferred) or handles with `recover`, exactly as for any other call that can fail. Without `try`, a false predicate is still a defect, so code that knows its input is valid is not forced to handle an error. `try` on the construction of a distinct type or of a refined type that names no error is `BONE-FAIL-002`. A record update of such a type, `try p with { … }`, fails the same way (@record-update).

#listing([Distinct and refined types.], ```bone
module identity

public type UserId = distinct Int64

public type Percent = refined Int64 where self >= 0 && self <= 100

public function admin() -> UserId effects { pure } {
    return UserId(1)
}

public function full() -> Percent effects { pure } {
    return Percent(100)
}

public function next(id: UserId) -> UserId effects { pure } {
    return UserId(id.value + 1)
}
```)

#listing([A refined type that fails with an error when constructed with `try`.], ```bone
module money

public enum MoneyError {
    negative,
}

public type Cents = refined Int64 where self >= 0 fails MoneyError.negative

public function parse_cents(input: Int64) -> Cents effects { fails<MoneyError> } {
    return try Cents(input)
}

public function cents_or_zero(input: Int64) -> Cents effects { pure } {
    return try Cents(input) recover {
        negative => Cents(0)
    }
}

test "construction with try can fail" {
    cents_or_zero(-5).value == 0 && cents_or_zero(250).value == 250
}
```)

== Generics <generics>

Records, enums, distinct and refined types, and functions may have type parameters. Trait methods, implementation methods and capability operations have no type parameters and no effect-row parameter (`BONE-PARSE-018`). Decided by the owner on 2026-12-20. A function with type parameters or an effect-row parameter cannot call itself by name, directly or through other functions it calls by name (`BONE-TYPE-019`, @recursion). Decided by the owner on 2026-12-20. In a type position every parameter is given explicitly (`Box<Int64>`). At a call, type arguments are inferred from the arguments, or all are given explicitly.

A value of a generic record or enum may be written without type arguments: `Option.some(3)`, `Option.none`, `Box { value = 1 }`. Each type parameter is taken from the expected type when that is an instance of the same generic type; a parameter still unknown is fixed by the first field or payload argument, in source order, whose declared type mentions it; a parameter still unknown after that is an error (`BONE-TYPE-016`). The expected type comes from a `return` or a body's final expression, a declared parameter, field or payload type, the target of an assignment, an annotated `let name: Type = value`, the other operand of `==` or `!=`, the other branch of an `if`, or an earlier arm of a `match` or `recover`. So `let empty = Option.none` is an error and `let empty: Option<Int64> = Option.none` is not.

*Type parameters range over data.* A type argument is a data type: a primitive, a record, an enum, a tuple, a list, a map, a distinct or refined type, or another type parameter. A capability type, or a type that holds one, is not a type argument, whether written or inferred (`BONE-TYPE-032`). Neither is a function type, or a type that holds one: there is no `List<function(Int64) -> Int64 effects { pure }>`, although function values are copyable (@value-semantics). `List` and `Map` follow the same rule, so a list or a map holds only data. Generic code may therefore copy, compare with `==` and `!=`, use more than once and discard a value of type `T` like any other data.

Capabilities obey different laws --- each is a unique token of authority, tracked by the name that holds it --- so code that is generic over both could only carry a capability around, and doing so would hide the authority from the signature. A capability is held where its type says so: in a parameter, or in a field declared with a capability type. Abstraction over _which_ capability is the job of capability interfaces (@capabilities), and abstraction over what a callback may do is the job of the effect-row parameter.

#listing([A generic record and function.], ```bone
module boxes

public record Box<T> {
    value: T,
}

public function unbox<T>(box: Box<T>) -> T effects { pure } {
    return box.value
}

public function three() -> Int64 effects { pure } {
    return unbox(Box<Int64> { value = 3 })
}
```)

== Traits <traits>

A trait names operations on data: equality-like comparisons, ordering, display. An `implementation` provides every operation of a trait for one concrete type. Only a function's type parameter may carry a trait bound (`BONE-PARSE-018`), and it carries at most one, `<T: Display>`; a call on a bounded value is resolved statically. Trait methods and implementation methods have no type parameters and no effect-row parameter (@generics). Decided by the owner on 2026-12-20. Trait methods take their receiver first and declare their effects. The receiver is `self: Self`, `self: borrow Self` or `self: inout Self`, and the rules of parameter modes (@parameter-modes) give each its meaning: a call on an `inout` receiver is written `inout value.method()`, and its receiver must be a place. An implementation's method takes its receiver in the mode of the trait's method (`BONE-TYPE-023`). Decided by the owner on 2026-12-15. Traits are for operations on data; abstraction over providers of authority uses capabilities (Chapter 6).

#listing([A trait-bounded generic function.], ```bone
module display

public trait Display {
    function display(self: Self) -> Text effects { pure }
}

implementation Display for Int64 {
    function display(self: Self) -> Text effects { pure } {
        return "a number"
    }
}

public function render<T: Display>(value: T) -> Text effects { pure } {
    return value.display()
}
```)

Traits are not generic, have no default methods, and each bound names one trait.

*`Self`.* In a trait `Self` is the type that implements it, kept abstract (@abstraction-contracts). In an `implementation` `Self` is the type written after `for`, wherever a type may be written: in the signatures, clauses and bodies of its methods and in the lambdas in them, by itself, as a type argument or inside another type, and as the bare type name of a `recover` arm or a `fails` line (@recover). In an implementation for `Int64`, `let copy: Self = self` and `let copy: Int64 = self` say the same, and a method's signature may write either where its trait writes `Self`, except that the receiver is written `Self`. Every rule for the type holds for `Self`: in an implementation for a type that holds a capability, `List<Self>` is `BONE-TYPE-032`. A message names the type, `Int64`, not `Self`. The type after `for` cannot name `Self` (`BONE-TYPE-023`). Decided by the owner on 2026-12-21.

*Coherence.* An implementation is declared in the package that declares the trait or in the package that declares the type (`BONE-TYPE-040`); a builtin type, a tuple and a type of the prelude belong to no package, so their implementations go with the trait. Two packages therefore never implement one trait for one type, and a program can always tell which implementation a call reaches (@packages). (Agreed with the owner on December 14, 2026.)

An implementation method may declare fewer effects than the trait's method, never more (`BONE-EFFECT-009`). A call through a bound is charged the trait's effects, whichever implementation it reaches; a call on a value of the concrete type is charged the implementation's own effects. Capability operations follow the same rule against their interface (@interfaces).

== Pattern matching <patterns>

`match` tries its arms in order. Patterns are:

- `_`, which matches anything; `true` and `false`;
- an `Int64` literal, `0`, `1_000`, `-1`, `0x7B` or `'{'`, and a `Text` literal, `"add"`, written as in an expression (@literals) and matching the one value they name; the `-` of a negative literal belongs to the pattern, which has no other arithmetic;
- an identifier, which binds the value;
- a variant with sub-patterns for its payload, `circle(radius)`; a payloadless variant is written bare at the top of an arm (`empty`) and as `empty()` inside another pattern, where a bare identifier is always a binding;
- a tuple of patterns, `(left, true)`;
- a record pattern, `Placed { shape, x = 0 }`, in which unnamed fields are not examined;
- alternatives, `red | green`, which match what any one of them matches;
- an `Int64` range, `0 .. 10`, which matches the integers from the first literal up to but not including the second, and a closed range, `'a' ..= 'z'`, which matches both bounds and the integers between.

Arms are separated by a newline or a comma; two arms on one line without a comma, `match b { true => false false => true }`, are `BONE-PARSE-001`. A line that begins with `(` starts the next arm, since a `(` at the start of a line never continues an expression (@lexical), so every arm may begin with a tuple pattern. A line that begins with `-` starts the next arm.

An arm may have a guard, `pattern if condition => value`. Guards are pure (@purity) and do not count toward exhaustiveness. A `match` MUST be exhaustive; an arm that can never be reached is an error. A `match` with no arms is allowed on an enum with no variants and has the never type.

*Literal patterns.* A literal pattern matches only a value of exactly `Int64` or `Text`, like `true` and `false` only a `Bool`; a literal of the other type, or against a distinct or refined type, is `BONE-MATCH-001`. A distinct or refined value is matched through its representation: `match id.value { 7 => … }`. A literal out of the range of `Int64` is `BONE-TYPE-029`, as in an expression. Two texts are the same literal when their bytes are equal after escapes, so `"\t"` and a tab written literally are one pattern. Literals cover only the values they name, so a `match` over an `Int64` or a `Text`, or over a position holding one, is exhaustive only with a `_` or a binding there (`BONE-MATCH-001`, whose message says so); and an arm that repeats a literal of an earlier guardless arm in the same position, with nothing else to match, is unreachable (`BONE-MATCH-001`). A line that begins with `-` outside any bracket of the arm value before it starts the next arm, so a negative literal pattern needs no comma; to continue an arm value with a subtraction on the next line, put the value in parentheses, so that the line beginning `- 1)` is inside them. Literal patterns may appear wherever patterns do: in `match`, after `is` (`command is "add"`, `found is some(0)`), in the arms of `recover`, and inside the patterns of a `fails` line. Decided with the owner on 2026-12-14. If a binding inside a pattern has the same name as a variant of the enum it would match, the compiler reports the collision instead of silently binding. The arms of a `recover` block use the same patterns, a bare type name, and `name: Type`, which binds a whole value of the type written (Chapter 7).

*Alternatives.* `p | q` matches a value that `p` or `q` matches. It may stand wherever a pattern may, at the top of an arm or inside another pattern: `red | green => …`, `some(red() | green())`, `(0, _) | (_, 0)`. `|` separates alternatives up to the `,`, the closing bracket, the `if` of a guard or the `=>` around them, so `circle(r) | ring(r, _)` has two alternatives and `some(a | b, c)` has one pattern with alternatives followed by `c`. A line that begins with `|` continues the pattern before it. `||` is never a pattern (`BONE-PARSE-016`); after `is` it is the Boolean operator, so `a is red || b is green` needs no parentheses.

- The alternatives are tried from left to right. The first one that matches binds the names, and the alternatives after it are not tried.
- Every alternative MUST bind the same names, and each name MUST have the same type in every alternative (`BONE-MATCH-003`). After `is`, no alternative binds anything.
- At the top of an arm a bare name is a variant in every alternative (`empty | full => …`). Inside another pattern a bare name binds, so a nested payloadless variant is written `empty()`.
- A guard is evaluated once, after the first matching alternative has bound the names. If the guard is false, the arm does not apply and the next arm is tried; the later alternatives of the same arm are not. With `(x, 9) | (_, x) if x > 5`, the value `(1, 9)` binds `x` to 1 in the first alternative and goes on to the next arm.
- Exhaustiveness counts an arm with alternatives as one arm per alternative. An alternative is unreachable when every value it matches is already matched by an earlier arm without a guard or by an earlier alternative of the same pattern (`BONE-MATCH-001`). So is an arm all of whose alternatives are unreachable.
- In a `recover` arm every alternative MUST concern the same error type (`BONE-FAIL-007`). Bare type names, `name: Type` and `()` are not alternatives (`BONE-PARSE-016`). A `fails` line is one pattern without alternatives; write one line per alternative (`BONE-PARSE-016`).

*Ranges.* `low .. high`, where `low` and `high` are `Int64` literals and either may be negative, matches the `Int64` values from `low` up to but not including `high`, as `..` does in a `for` loop: `0 .. 10` matches the ten values 0 to 9. A range MUST have `low < high`; an empty range matches nothing and is `BONE-MATCH-001`. A bound that is not a literal is `BONE-PARSE-016`. A literal out of the range of `Int64` is `BONE-TYPE-029`. Like an integer literal, a range matches only a value of exactly `Int64` (`BONE-MATCH-001`). Ranges and literals may overlap, and the first arm that matches wins. An arm whose range is covered by earlier guardless literals and ranges in the same position, with nothing else to match, is unreachable (`BONE-MATCH-001`). An `Int64` position is exhaustive only with a `_` or a binding there, whatever ranges and literals cover (`BONE-MATCH-001`). In the header of a `for` loop or quantifier, `x is 0 .. 10` reads `0 .. 10` as the pattern; to compare a range with a source, write the comparison in the body. `low ..= high` is the closed range: it matches the values from `low` to `high`, both included, and MUST have `low <= high` (`BONE-MATCH-001` otherwise); `5 ..= 5` matches 5 alone, and `0 ..= 0x7FFF_FFFF_FFFF_FFFF` reaches the largest `Int64`. The bounds of either kind are any `Int64` literals, decimal, hexadecimal or character, and may be mixed: `'0' ..= 0x39`. A half-open range whose high bound is a character literal is `BONE-PARSE-016`, whose message suggests `..=`: `'a' .. 'z'` would leave out `'z'`. `..=` is not a range in a `for` loop or a quantifier (`BONE-PARSE-030`). Decided by the owner on 2026-12-15.

Decided with the owner on 2026-12-14.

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

public function hex_value(byte: Int64) -> Int64 effects { pure } {
    return match byte {
        '0' ..= '9' => byte - '0'
        'a' ..= 'f' | 'A' ..= 'F' => (byte - 'A') % 32 + 10
        _ => -1
    }
}

test "alternatives and ranges" {
    let operator = Token.minus is plus | minus
    operator && precedence(Token.star) == 2 && digit_kind(55) == "digit" && digit_kind(122) == "letter"
    && hex_value('7') == 7 && hex_value('c') == 12 && hex_value('g') == -1
}
```)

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

Variant tests decided with the owner on 2026-12-14; binding tests decided by the owner on 2026-12-15.

#listing([Nested patterns and a guard.], ```bone
module packets

public record Packet {
    ignored: Bool,
    data: (Int64, Bool),
}

public enum Envelope {
    wrapped(packet: Packet),
    empty,
}

public function extract(value: Envelope) -> Int64 effects { pure } {
    return match value {
        wrapped(Packet { data = (number, true) }) if number > 0 => number
        wrapped(Packet { data = (number, _) }) => 0 - number
        empty => 0
    }
}
```)

== Equality <equality>

`==` and `!=` are structural on `Int64`, `Bool`, `Text`, `Bytes`, `()`, records, enums, tuples, lists, maps, and distinct and refined types whose representations have equality. Two texts, or two byte strings, are equal when they have the same bytes. Two lists are equal when they have the same length and equal elements in the same positions. Two maps are equal when they have the same keys with equal values; their insertion order does not matter. Capabilities and function values have no equality. The data fields of a capability are data and have the equality of their types.

== Lists <lists>

`List<T>` is an ordered sequence of values of one data type `T`. It is a generic type of the prelude (@prelude), visible without `use`; the compiler knows it only where syntax needs it: literals, indexing, `+` and `for`.

- `[a, b, c]` is a list literal and `[]` the empty list (@literals).
- `xs + ys` is a new list with the elements of `xs` followed by those of `ys`; both have the same list type. `xs += ys` appends to a list held in a place (@mutation). There is no `+` of a list and a single element: write `xs += [x]`.
- `xs[i]` is the element at position `i`, counting from 0; the index is an `Int64`. An index outside `0 .. length(xs) - 1`, including a negative one, is a defect: the program stops with `BONE-RUNTIME-INDEX-OUT-OF-RANGE` and the message `index N is out of range for a list of length M`, located at the `xs[i]` expression. Like overflow, it cannot be recovered.
- `xs[i]` is also a place, so `xs[i] = v` and `xs[i] += 1` replace one element of a list in a `var` local or an `inout` parameter, and places nest: `grid[r][c] = v`, `order.items[i].count += 1`, `xs[i].name = n` (@mutation).
- `get(xs, i)` is `Option.some` of the element, or `Option.none` when `i` is not a position in `xs`. `length(xs)` is the number of elements.
- `slice(xs, start, end)` is a new list of the elements of `xs` from position `start` up to, not including, `end`. It requires `0 <= start <= end <= length(xs)`, as `slice` on bytes does, and takes time in proportion to `end - start`; the result shares nothing with `xs` that a change to either could reach (@collection-values). There is no slicing syntax. Decided by the owner on 2026-12-15.
- `==` and `!=` compare length and elements (@equality). Lists have no ordering.

Indexing anything other than a list, a map or bytes (@bytes), or a list or bytes by something other than an `Int64`, is `BONE-TYPE-036`. A list cannot hold a capability or a function (`BONE-TYPE-032`), cannot be written with record syntax (`List<Int64> {}`) or matched by a record pattern (`BONE-TYPE-038`), and cannot be matched by a list pattern: there are no list patterns.

#listing([Lists: literals, appending, indexing and assigning by position, `get`, and a loop over the positions.], ```bone
module scores

function total(scores: List<Int64>) -> Int64 effects { pure } {
    var running = 0
    for score in scores {
        running += score
    }
    return running
}

function curved(scores: List<Int64>, bonus: Int64) -> List<Int64> effects { pure } {
    var adjusted = scores
    for index in 0 .. length(adjusted) {
        adjusted[index] += bonus
    }
    return adjusted
}

test "a list is a value" {
    var scores = [70, 85, 90]
    let before = scores
    scores += [100]
    scores[1] = 88
    let shifted = curved(scores, 5)
    let unchanged = before == [70, 85, 90] && scores == [70, 88, 90, 100]
    unchanged && shifted[3] == 105 && get(scores, 9) == Option.none && total(scores) == 348
}
```)

#listing([`bounds.bone`: an index taken from outside.], ```bone
module bounds

@entry
public function launch(index: Int64) -> Int64 effects { pure } {
    let values = [10, 20, 30]
    return values[index]
}
```)

#listing([`bone run bounds.bone -- 3`: an index out of range is a defect, and the run exits with status 1.], ```text
bone: runtime error [BONE-RUNTIME-INDEX-OUT-OF-RANGE] bounds.bone:6:12: index 3 is out of range for a list of length 3
```)

== Maps <maps>

`Map<K, V>` associates keys of one data type `K` with values of one data type `V`, each key at most once. It is a generic type of the prelude like `List`.

- `[k1: v1, k2: v2]` is a map literal and `[:]` the empty map (@literals). A key written twice in a literal keeps the position of its first occurrence and the value of its last.
- A map remembers insertion order, and iteration (`for (k, v) in m`, quantifiers) and `keys(m)` follow it, so a program visits entries in the same order in every run. Replacing the value of a key keeps its position; removing a key keeps the order of the others; inserting a removed key again puts it at the end.
- Keys are compared with `==`, so a key may be of any data type: `Int64`, `Text`, a record, an enum, a tuple, even a list. Maps are hashed: looking up, inserting or replacing a key takes expected constant time; `remove` takes time linear in the number of entries, since it keeps the order of the others. The hash is internal to the back end and never observable: it agrees with `==` and does not affect iteration order. Decided by the owner on 2026-12-15.
- `m[k]` is the value for key `k`. Reading a key the map does not hold is a defect: the program stops with `BONE-RUNTIME-KEY-NOT-FOUND` and the message `the map has no entry for this key`, located at the `m[k]` expression.
- `m[k] = v` inserts the entry, or replaces its value, in a map held in a `var` local or an `inout` parameter. `m[k] += 1`, `m[k].field = v` and `m[k][i] = v` read the entry first, so they need the key to be present (a defect otherwise).
- `get(m, k)` returns `Option<V>`; `remove(m, k)` returns the map without the key's entry (the same map when it has none); `length(m)` is the number of entries; `keys(m)` is a `List<K>` of the keys in insertion order.
- `m1 == m2` holds when both maps have the same keys and equal values for each; insertion order does not matter for equality. Maps have no ordering and no `+`.

A map indexed by a value that is not of its key type is `BONE-TYPE-036`; the restrictions on capabilities, functions and record syntax are those of lists.

#listing([Maps: literals, insert or replace through an `inout` parameter, `get`, `remove`, `keys`, and equality that ignores insertion order.], ```bone
module stock

function restock(stock: inout Map<Text, Int64>, item: Text, amount: Int64) -> ()
effects { pure }
requires { amount > 0 }
ensures { length(stock) >= length(old(stock)) }
{
    stock[item] = match get(stock, item) {
        some(count) => count + amount
        none => amount
    }
}

test "a map keeps insertion order" {
    var stock = ["apple": 3, "pear": 0]
    restock(inout stock, "plum", 7)
    restock(inout stock, "apple", 2)
    stock = remove(stock, "pear")
    keys(stock) == ["apple", "plum"] && stock["apple"] == 5 && stock == ["plum": 7, "apple": 5]
}
```)

== Collection literals and their types <literals>

A literal's element type (or key and value types) comes from the type the context expects, when there is one: the declared type of a `let` or `var`, a parameter, a return type, a field, the target of an assignment, or the other operand of `+`, `==` or `!=`, as for generic constructors (@generics). Otherwise it is the type of the first element (or entry) whose type can be told on its own, and every other element MUST have that type (`BONE-TYPE-035`). So `[[], [1]]`, `[Option.none, Option.some(a)]` and `[[:], ["q": 1]]` need no annotation, but `[[], []]` and `[Option.none, Option.none]` do.

`[]` and `[:]` need an expected type: `let empty: List<Int64> = []` and `var stock: Map<Text, Int64> = [:]` are valid, `let empty = []` is `BONE-TYPE-035`, and so is `[:]` where a list is expected or `[]` where a map is expected. A literal that mixes elements and `key: value` entries is `BONE-PARSE-029`. The elements of a literal are evaluated from left to right. `bone fmt` gives a multi-line literal a trailing comma (@canonical).

== Collections are values <collection-values>

A list or a map is a value like a record (Chapter 5). Assigning, passing, returning or storing one gives an independent copy, and changing the copy never affects the original, at any depth of nesting: lists in records, records in lists, lists of lists, maps of lists, lists passed to a function or as `inout` arguments. Changing an element of a list in a `var` builds, as far as the program can observe, a new list and stores it in the variable.

An implementation MAY update a list, a map or a text in place, without copying, when no other value can observe the change; it MUST NOT let two values share a change. The WebAssembly back end does this (@runtime-representation), and the language guarantees the cost it allows: in a `var` local, appending to a list with `+=` and assigning one element by index take amortized constant time per element, and appending to a text or bytes with `+=` takes time in proportion to the bytes added. The same holds through `inout`: a whole `var` local or `inout` parameter passed as an `inout` argument to a call that cannot fail is not copied, so a function that appends one element, or one text, per call to an `inout` argument takes amortized constant time per element. A call that can fail leaves its `inout` arguments as they were (@calling-try), so its callee writes to a copy, made once per call; so does a callee whose contract takes `old(…)` of the parameter, unless the contract reads it only as `length(old(p))` or `byte_length(old(p))`: then the snapshot keeps the length alone, which is the same value, and the parameter is not copied (@data-gaps).

The memory of a value that no variable, parameter, `old(...)` snapshot, value under construction or pending result can reach any more is reused before memory grows, so a loop whose live values stay bounded runs in bounded memory. Whether a program exhausts memory (`BONE-RUNTIME-VALUE-LIMIT`) depends on how much data it holds at once, not on how much it has built. Freeing takes time in proportion to the objects freed, and that time counts toward the step limit like any other work (@execution-limits). Decided by the owner on 2026-12-14.

== Type annotations

Parameters, results and the fields of records and enums always have declared types. Local bindings are inferred. Public functions also declare their effects (@rows), so a public signature is complete without reading its body.

#status-table((
  ([`Int64`, `Bool`, `Text` literals and equality, `()`, never], [Implemented]),
  ([Text `+`, `+=`, ordering, `length`, `to_text`, `to_int`], [Implemented]),
  ([Text byte offsets, slicing, searching, splitting, base conversion], [Implemented]),
  ([`pad_start`, `ascii_upper`; the integer functions `bit_and`, `bit_or`, `bit_xor`, `bit_not`, `shift_left`, `shift_right`, `shift_right_logical`, `min`, `max`, `abs`, `clamp`], [Implemented]),
  ([Text characters and code points; `Bytes`: literals, indexing, `length`, `get`, `+`, `+=`, `slice`, `find`, `to_bytes`, `to_text`, equality, ordering, program arguments], [Implemented]),
  ([Records, enums, tuples, structural equality], [Implemented]),
  ([Record update `with`], [Implemented]),
  ([Rejecting a record, or an enum with no base case, that contains itself], [Implemented]),
  ([Variant test `is`], [Implemented]),
  ([Binding tests `e is some(x)` in conditions, `&&` chains and guards], [Implemented]),
  ([Distinct and refined types; checked construction], [Implemented]),
  ([`.value`; refined `fails` and construction with `try`], [Implemented]),
  ([Generics over data, traits with one bound, static dispatch], [Implemented]),
  ([Patterns, guards, exhaustiveness, zero-arm `match`], [Implemented]),
  ([`Int64` and `Text` literal patterns], [Implemented]),
  ([Or-patterns and `Int64` range patterns, half-open and closed], [Implemented]),
  ([`List<T>`, `Map<K, V>`: literals, `+`, `+=`, indexing and index places, `get`, `length`, `slice` on lists, `remove`, `keys`, equality], [Implemented]),
  ([Element-type inference for collection literals], [Implemented]),
  ([In-place update of unshared lists, maps and texts; amortized constant-time append and element assignment], [Implemented]),
  ([Sets, sorting and other library algorithms], [Later (Chapter 12)]),
))

= Values, mutation and parameter modes

== Value semantics <value-semantics>

This is the language's rule for data:

- *Data is copied.* Assigning a value, passing it, returning it or storing it in a record produces an independent copy. No two variables ever observe each other's changes.
- *Aggregates are immutable.* A record, enum value, tuple, text, list or map never changes once built. "Changing a field" of a `var` record, or an element of a `var` list, builds a new value and stores it in that variable. An implementation may do this in place when no other value can observe it (@collection-values).
- *Mutation is local.* Only `var` bindings and `inout` parameters can be assigned, and only `inout` parameters carry a change back to the caller.
- *Only capabilities are move-only*, together with records, enums and tuples that hold one in a field declared with a capability type, and bound capability operations: `console.write` taken as a value _carries the authority_ of `console`, so it, and a tuple that holds it, is move-only too, and so is a lambda that captures any of these (@lambdas). Using a move-only value by value moves it out of its local, and any later use of that local is an error (`BONE-OWNERSHIP-001`). Taking an operation as a value uses its capability by value, so `let write = console.write` moves `console`, and taking it from a `borrow` or `inout` parameter is `BONE-OWNERSHIP-006`. The one exception is a bound operation written as the argument for a `borrow` parameter: it borrows its capability for the call, as passing the capability `borrow` would, and the capability may be a `borrow` parameter itself. Moving a field or tuple element of capability type out of a local moves the whole local: there are no partly moved values. Calling a function value that carries authority moves nothing: the call borrows it, wherever it is held, in a local, a tuple element of one or a parameter, so `let write = console.write` followed by `write("a")` and `write("b")` is allowed. Decided by the owner on 2026-12-19. Reading a data field before that copies it and moves nothing. So does reading a data field of a capability (@capabilities), whatever the capability's mode. A moved local cannot be given a value again (`BONE-OWNERSHIP-001`); which values may replace a capability a local still holds is stated in @mutation.
- *Function values are data.* A function value that carries no authority --- a named function, a lambda that captures no capability (@lambdas), a function-typed parameter or field --- may be copied, stored, called any number of times and assigned again, like an `Int64`. It still has no equality and is not a type argument (@generics), so it cannot be an element of a list or a map. A generic function is not a value (`BONE-TYPE-020`: call it, or wrap the call in a function with concrete types), nor is an enum variant with a payload (@enums), and neither are the prelude's intrinsic functions and the functions it declares several times (`BONE-TYPE-034`, @prelude).
- *There is no memory management in the language.* There are no reference values, no lifetimes, no destructors and no user-visible allocation. The runtime owns memory; because aggregates are immutable it may share them freely, so a copy costs nothing observable.

#listing([A copy is independent of the original.], ```bone
module copies

record Point {
    x: Int64,
    y: Int64,
}

function independent() -> Bool effects { pure } {
    var a = Point { x = 1, y = 2 }
    let b = a
    a.x = 5
    return b.x == 1 && a.x == 5
}

test "copies are independent" independent()
```)

#listing([Function values are copied and called more than once.], ```bone
module functions

record Steps {
    first: function(Int64) -> Int64 effects { pure },
    second: function(Int64) -> Int64 effects { pure },
}

function increment(x: Int64) -> Int64 effects { pure } {
    return x + 1
}

function double(x: Int64) -> Int64 effects { pure } {
    return x * 2
}

function twice(f: function(Int64) -> Int64 effects { pure }, x: Int64) -> Int64 effects { pure } {
    return f(f(x))
}

function run(steps: Steps, x: Int64) -> Int64 effects { pure } {
    return steps.second(steps.first(x))
}

test "a function value is data" {
    var steps = Steps { first = increment, second = double }
    let saved = steps
    steps.first = double
    twice(increment, 1) == 3 && run(saved, 1) == 4 && run(steps, 1) == 4 && saved.first(0) == 1
}
```)

== Bindings <bindings>

`let` binds a name to a value for the rest of the block. `var` declares a mutable local, which MUST be initialized where it is declared (`var x: T` alone is a syntax error). Expression-valued `if` and `match` initialize a binding in one step when the value depends on a condition.

=== Destructuring <destructuring>

`let` may bind several names at once by giving a pattern in place of the name: `let (quotient, remainder) = divide(17, 5)`. The pattern is a tuple pattern or a record pattern, written as in a `match` arm (@patterns): its parts may be names, `_`, literals, variants, ranges, alternatives, and further tuple and record patterns, and a bare name inside it always binds. `let name = e` and `let _ = e` keep their meaning. Decided by the owner on 2026-12-14.

- The pattern MUST be irrefutable: it matches every value of its type, which means a `match` with this pattern as its only arm would be exhaustive. A tuple or record pattern whose parts are names and `_` is irrefutable. A literal, a range, or a variant of an enum that has more than one variant is not (`BONE-MATCH-004`, whose message points to `let … else` and `match`).
- In `let (a, b): (Int64, Text) = e` the type is the type of the whole value, and the pattern is checked against it.
- `e` is evaluated once. Then the parts are bound from left to right as written. The names are immutable bindings for the rest of the block, as with `let`. Two names in one pattern MUST differ (`BONE-RESOLVE-003`).
- Every name binds data (`BONE-TYPE-028`, as in every pattern). A position that holds a capability or a bound operation is written `_`. A destructuring `let` uses the value of `e` the way `let x = e` does. So when `e` is a local that holds a capability, the whole local is moved, and the capability in the `_` position is not bound to anything (@value-semantics). To read the data parts of such a local without moving it, read them by field or element: `let n = pair.1`.
- `var` declares exactly one name. `var (a, b) = e` is `BONE-PARSE-032`: destructure with `let` and copy into a `var`. A tuple of places is not a place, so `(a, b) = (b, a)` is `BONE-TYPE-025`. Parameters are names (@functions).

*`let … else`.* `let pattern = e else { … }` accepts any pattern, including a refutable one. When the value matches, the names are bound as above. When it does not match, the block runs, and the block MUST NOT complete normally: like the block of `require … else` (@defects), it ends with `return`, `fail`, `panic`, `break` or `continue` (`BONE-TYPE-002`). The names are not visible in the block. If the pattern always matches, the block is unreachable (`BONE-MATCH-001`); so is the block after a plain name, `let x = e else { … }`. At the top of the pattern a bare name binds, so a payloadless variant is written `empty()`. Like `require`, `let … else` is a termination statement, which a contract or predicate block does not contain (`BONE-CONTRACT-002`).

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

== Mutation <mutation>

Assignment targets a _place_: a `var` local or an `inout` parameter, or a path of record fields, tuple elements, list indexes and map keys rooted in one (`order.total = 0`, `pair.0 += 1`, `grid[r][c] = true`, `stock["plum"] = 7`, `order.items[i].count += 1`). Assigning to a place rebuilds the aggregates along the path, as far as the program can observe, and stores the new value in the local. A place rooted in a `let` binding, a by-value or `borrow` parameter, a loop variable, a call result or a literal is `BONE-TYPE-025`; so is a place that ends in `.value` (@distinct). A data field of a capability is not part of a place: `approver.limit = 0` is `BONE-TYPE-025`, even when `approver` is a `var` local; `approver = approver with { limit = 0 }`, in the declaring module, replaces the whole capability under the rules below.

*Evaluation order.* In `p = e`, the index expressions of `p` are evaluated first, from left to right, then `e`; then the place is checked (list bounds; map keys on the path) and written. In `p op= e`, the index expressions are evaluated, the place is read (bounds checked), then `e` is evaluated, and the place is written (bounds checked again). `p op= e` therefore means `p = p op e` with `p` read before `e` runs: if `e` itself changes `p`, the result is still the old `p` combined with `e`. A map place written with `=` inserts a missing key; every other step through a map needs the key to be present.

An element of a list or map cannot be passed as an `inout` argument (`BONE-OWNERSHIP-004`): pass the whole collection, or assign the element afterwards. What else cannot be passed as `inout` is listed in @parameter-modes. An element passed as a `borrow` argument, or as a receiver a method takes by `borrow`, is copied, since `borrow` of data is the same as by value (@parameter-modes): the call does not take its place, so another argument of the call may change the list or map, and the callee receives the element as it was when the argument was evaluated. Decided by the owner on 2026-12-15.

*Places that hold a capability.* An assignment MUST NOT lose track of where the authority it stores comes from (`BONE-AUTHORITY-001`). The _sources_ of a value are the capability parameters of its function, and in a wrapper's operation the wrapper's source, that the capabilities and bound operations it holds derive from:

- a capability parameter is its own source, and a local has the sources of the value it holds;
- a capability built from nothing, `FixedClock {}`, has none, and a wrapper has the sources of the capability it is built from (@wrappers); `x with { … }` on a capability has the sources of `x`, and `Self` in an operation those of the capability's source, or none when it has no source (@capabilities);
- a call whose callee declares `authority { result derives_from p }` has the sources of its argument for `p`, and an operation declared `derives_from Self` those of its receiver; a bound operation has the sources of its capability; a lambda has the sources of the values it captures (@lambdas);
- a call of a function that returns a capability, or a function type, without an `authority` clause has none, and so has a call of an operation that returns one without `derives_from Self` (@wrappers), decided by the owner on 2026-12-23;
- a tuple, and each of its elements, has the sources of all its elements, and a block, `if`, `match` or `try` those of every value it may produce;
- the sources of a record or enum value that holds a capability, and of a capability read from a field of one, are not known, and neither are those of a capability returned by a call of a function value, nor those of a tuple, block, `if`, `match` or `try` with a part whose sources are not known. A call whose result is a tuple that holds a capability has sources that are not known whatever its callee: only a result that is a capability can derive from nothing or from what an `authority` clause names (`BONE-PARSE-016`), so `pair().0.now()` is `BONE-TYPE-015`. Decided by the owner on 2026-12-23.

A place whose type holds a capability or a bound operation is assigned under these rules:

- A field or tuple element of a place cannot be assigned: `target.root = source.root`, where `target` is an `inout` parameter of a record type with a field `root: capability Root`, is an error, and so is `pair.0 = console`.
- A whole `var` local or `inout` parameter may be assigned only a value whose sources are known and are those of the value it holds. Its capabilities and its bound operations are compared apart. A lambda that carries authority counts as a bound operation here. So `var clock = FixedClock {}` followed by `clock = FixedClock {}` is allowed, and so is `var narrow = root.restrict()` followed by `narrow = root.restrict()`; `var value = left` followed by `value = right`, where `left` and `right` are capability parameters, is an error, and so is `target = source`, where both are of a record type that holds a capability.

Assignments of data are not restricted. Decided by the owner on 2026-12-20.

Record update, `p with { field = value }`, builds a new record equal to an existing one except for the named fields; it is the compact way for an `ensures` clause to say "everything else is unchanged" (@record-update).

== Parameter modes <parameter-modes>

#spec-table(
  (0.9fr, 2.6fr),
  ([Mode], [Meaning]),
  (
    ([by value (no keyword)], [The callee receives a copy. For a capability or a bound capability operation, the argument is moved.]),
    ([`borrow T`], [The callee may read the argument but not move it. For data this is the same as by value; for a capability it lets the caller keep using it after the call.]),
    ([`inout T`], [The argument MUST be a place. The callee works on a copy; when it returns normally, the final value is written back to the place. A call that fails or stops writes nothing back.]),
  ),
)

*What may be passed `inout`.* An `inout` argument, or the receiver of a method whose receiver is `inout`, MUST be a place that may be written: a `var` local or an `inout` parameter, or a path of record fields and tuple elements in one. Anything else is `BONE-OWNERSHIP-004`, and the message says which of these it is: an element of a list or map, at any depth of the path (its index would be evaluated for the call and again for the write-back); the `.value` of a distinct or refined value (@distinct); a name a lambda captures (@lambdas); a `let` binding or a name bound by a pattern, such as a loop variable; a by-value or `borrow` parameter; or a temporary value, such as a call's result or a literal. Decided by the owner on 2026-12-15.

*The places a call takes.* A call evaluates its arguments from left to right; then it takes the places of its `inout` and `borrow` arguments and of an `inout` receiver, and runs. An argument passed `borrow` that is not a place, or is an element of a list or map, is a copy, and the call takes no place for it (@mutation). While the arguments are evaluated, any of them may read a place the call takes, wherever the `inout` argument is written: in `report(inout p, found(code, current(p), message))`, `found` receives the token `p` holds before the call. The read is a value (@value-semantics); nothing the callee does to `p` reaches it. A call inside an argument may also borrow the place, which reads it. A lambda written as an argument may capture the local, and receives the same value. An argument MUST NOT change or move a place the call takes: passing an overlapping place `inout` to a call inside an argument, as in `put(inout p, bump(inout p))` or `put(bump(inout p), inout p)`, is `BONE-OWNERSHIP-002`; assigning to an overlapping place inside an argument, or moving a capability out of it, is `BONE-OWNERSHIP-003`. Decided by the owner on 2026-12-15.

Two arguments of one call MUST NOT name overlapping places if either is `inout` (`BONE-OWNERSHIP-002`): `swap(inout pair.0, inout pair.1)` is allowed, `swap(inout pair.0, inout pair.0)` is not, and neither is `f(inout p, inout p.at)` or `f(inout p, borrow p)`. A capability or bound capability operation cannot be moved out of a `borrow` or `inout` parameter (`BONE-OWNERSHIP-006`), nor in a `match` or `recover` guard (`BONE-OWNERSHIP-005`). An `inout` parameter is visible in the callee's `ensures` clause with its final value, and `old(…)` gives its value on entry. Decided by the owner on 2026-12-15. Which parts of an `inout` parameter the callee may change is its write set (@write-sets). Decided by the owner on 2026-12-25.

#listing([`inout` and disjoint places.], ```bone
module swapping

record Pair {
    left: Int64,
    right: Int64,
}

function swap(a: inout Int64, b: inout Int64) -> () effects { pure }
ensures { a == old(b) && b == old(a) }
{
    let saved = a
    a = b
    b = saved
}

function swapped() -> Pair effects { pure } {
    var pair = Pair { left = 1, right = 2 }
    swap(inout pair.left, inout pair.right)
    return pair
}

test "swap exchanges the fields" swapped() == Pair { left = 2, right = 1 }
```)

*The `inout` marker.* An argument passed to an `inout` parameter is written with `inout` before it, at the call: `withdraw(inout account, 50)`, or with a name, `withdraw(account = inout savings, amount = 50)`. The marker is required exactly when the parameter is `inout`: a missing marker is `BONE-TYPE-039`, naming the parameter, and so is a marker before an argument to a by-value or `borrow` parameter. A `borrow` argument has no marker. The rule is the same for every call that can pass `inout`: functions, capability operations, trait methods, and calls through function values, whose type says which parameters are `inout` (`function(inout Account, Int64) -> () effects { pure }`). The marker shows, where the call is written, every place the call can change, as `try` shows every place a function can end early.

*The receiver of a method.* A trait method's receiver, `self`, is a parameter like any other: it may be `self: Self`, `self: borrow Self` or `self: inout Self`, and the rules above give each mode its meaning (@traits). Decided by the owner on 2026-12-15. A trait method whose receiver is `self: inout Self` is called with the marker before the call: `inout counter.bump()`, `let next = inout board.left.advance()`. Before a method call, `inout` marks the call's receiver, the value before the last dot; it is required exactly when the receiver is `inout` (`BONE-TYPE-039`). A call's result is never a place, so the two uses cannot be confused: `show(inout counter.bump())` passes the result of `bump` to `show` and marks `counter`. With `try`, `try` comes first: `try inout account.take(5)`. `inout` anywhere else, or before part of an argument (`f(inout x + 1)`), is `BONE-PARSE-031`.

#status-table((
  ([Copying, immutable aggregates, local mutation], [Implemented]),
  ([Move-only capabilities and bound capability operations; no partial moves; calls that borrow], [Implemented]),
  ([Copyable function values], [Implemented]),
  ([`let`, initialized `var`, place assignment, compound assignment], [Implemented]),
  ([Destructuring `let`; `let … else`], [Implemented]),
  ([Index places, nested places, evaluation order of assignment], [Implemented]),
  ([`borrow` and `inout`; overlap checking], [Implemented]),
  ([Reading a place beside an `inout` argument of the same call], [Implemented]),
  ([Record update `with`], [Implemented (@record-update)]),
  ([Call-site marker for `inout`], [Implemented]),
))

= Effects and capabilities

== Effect rows

Every function type carries an effect row: the set of things the function may do besides computing its result. It is written `effects { … }`; `effects { pure }` and `effects { }` both mean the empty row. Entries are separated by a newline or a comma (`effects { panic diverge }` is `BONE-PARSE-001`). The order of entries in a row has no meaning.

#spec-table(
  (1fr, 2.4fr),
  ([Effect], [Meaning]),
  (
    ([`panic`], [May stop the program with a defect (@defects).]),
    ([`diverge`], [May not terminate. A `while` or `loop` that can repeat needs a `decreases` clause unless its function's row, declared or inferred, includes `diverge` (@loops); a `for` loop needs neither (@for).]),
    ([`fails<E>`], [May fail with an error of type `E` (Chapter 7).]),
    ([`name<c>`], [Performs the operation `name` on capability `c`, for example `console.write<console>`. Inside a capability's own operations, `Self` names the capability: `console.write<Self>`.]),
  ),
)

Effect names are dotted lowercase paths that name a resource and an action (`console.write`, `configuration.read`, `expense.decision.publish`). A program may name its own; only the standard host profile's names (@host) have meaning to the host. Every effect other than `panic`, `diverge` and `fails<E>` MUST be parameterized by a capability: there is no ambient effect.

== Declared and inferred rows <rows>

A public function MUST declare its row. A private function's row is inferred from its body, including through recursion. A declared row MUST contain every effect the body performs. A call performs the callee's row with its capability parameters replaced by the actual arguments, and its effect-row parameter by the effects the call infers for it (@callbacks). A call that performs effects its caller does not declare is one `BONE-EFFECT-002`, at the call; its message names those effects in the order of the callee's row: `call performs panic and diverge, which quiet does not declare`. Decided by the owner on 2026-12-20.

`pure` means only "no effects". A pure function may still stop with a runtime error such as overflow; that is a defect, not an effect.

== Capabilities <capabilities>

An effect row says what may happen; a capability value says which authority enables it. A capability declaration lists its data fields, if it has any, and then its operations. Either none of them has a body or all of them have one (`BONE-PARSE-019`):

- A capability that has no source and no data field, implements no interface and whose operations have no bodies is an _interface_. Decided by the owner on 2026-12-23. Only an interface has operations without bodies: in a capability that has a source, implements an interface or has a data field, an operation without a body is `BONE-PARSE-019`. Decided by the owner on 2026-12-23. The host provides the operations of an interface it knows: `bone run` provides the prelude's `Console`, `ErrorConsole` and `Configuration` (@host); an embedding host may provide others. Any capability may also implement an interface in Bone (@interfaces).
- A capability whose operations have bodies is ordinary Bone code. It may use the capabilities it holds: its source, when it is a wrapper (@wrappers).

A function receives a capability as a parameter, `console: capability Console`, and calls its operations, `console.write("…")`. Authority comes into a program only through the entry point, where the host supplies a capability for each of its capability parameters, and through a test's parameter (@tests). A capability whose operations are Bone code and that has no source holds no authority and is built from nothing but its data, `FixedClock {}`; its operations can reach no host operation. An interface cannot be built (`BONE-TYPE-015`).

A capability is built only in the module that declares it: a capability literal `C { … }` anywhere else is `BONE-AUTHORITY-002`, even when `C` is public and imported. Another module gets one by calling a function of that module. A module of the same path in another package is another module (@packages), and a literal in a lambda, a test or a contract is in the module it is written in. Decided by the owner on 2026-12-19.

#listing([A capability built from nothing, handed out by a function of its module.], ```bone
module clocks

public capability FixedClock {
    function now() -> Int64 effects { pure } {
        return 1_700_000_000
    }
}

public function fixed() -> capability FixedClock effects { pure } {
    return FixedClock {}
}
```)

#listing([Another module builds none: `stamp` is an error, `stamp_fixed` checks.], ```bone
module report

use clocks.{FixedClock, fixed}

function stamp() -> Int64 effects { pure } {
    let clock = FixedClock {}
    return clock.now()
}

function stamp_fixed() -> Int64 effects { pure } {
    let clock = fixed()
    return clock.now()
}
```)

```text
report.bone:6:17: error[BONE-AUTHORITY-002]: capability clocks::FixedClock is built only in module clocks; call a function of that module
```

The message names the capability's module as a `use` path in the literal's package names it: a module of a dependency after the dependency's name (@packages), as in `capability stamps.clocks::Stamp is built only in module stamps.clocks; …`, where `stamps` is the dependency. Decided by the owner on 2026-12-23.

*Data fields.* A capability may carry data in fields, declared like a record's, `limit: Int64`, before its operations; the source, if any, stays in its `from` clause and is not a field. A field's type is data: one that is or holds a capability or a bound operation is `BONE-TYPE-042`. Two fields of one name, or a field with the name of the source or of an operation, are `BONE-TYPE-013`.

- *Building.* A capability literal gives its source, if any, and every field, by name, as a record literal does (@records), in any order and evaluated in the order written; a field that is missing, unknown, given twice or of the wrong type is `BONE-TYPE-013`. `with` builds a copy with other data (@record-update). Both are allowed only in the module that declares the capability (`BONE-AUTHORITY-002`).
- *Reading.* Code that can name the capability's type reads its fields, `approver.limit`, whatever the mode of the value: a `borrow` parameter, a local, `Self`. A read copies the data and moves nothing (@value-semantics), so contracts in any module may state them: `requires { cents <= approver.limit }`. A name after `.` that is neither a field nor an operation of the capability, the source included, is `BONE-TYPE-015`. A value of an interface type has no fields to read.
- *Immutable.* A field never changes: assigning to one is `BONE-TYPE-025` (@mutation). A capability with other data is a new capability, built with `with`.
- A capability is not matched by a pattern: a record pattern of a capability type is `BONE-MATCH-001`. Capabilities have no equality, and their fields compare as data (@equality).

*Inside an operation.* In the body and the contracts of a capability's operations, its source and its fields are in scope by their bare names, as parameters are: `limit` is the receiver's `limit`. A parameter of an operation with the name of the source or of a field is `BONE-RESOLVE-003`; a `let` may hide either, as it may hide a parameter. `Self` is the capability the operation was called on, as a value: it is used as a `borrow` parameter of type `capability C` is, so its fields can be read (`Self.limit`), its operations called, and it can be passed `borrow` or be the left side of `with`, but it cannot be moved (`BONE-OWNERSHIP-006`) or returned. The source is used as `Self` is, as a `borrow` parameter: its operations can be called and it can be passed `borrow`, but moving it, returning it, taking its operation as a value other than for a `borrow` parameter, or capturing it other than in a lambda written for one is `BONE-OWNERSHIP-006`. Decided by the owner on 2026-12-25. Its sources are the capability's source, and it has none in a capability without one (@mutation). An interface's operations have no body, so no `Self` value. Decided by the owner on 2026-12-23.

#listing([A logical permission that carries data. Only `approval` builds an `Approver` or copies one; any module reads its limit.], ```bone
module approval

public capability Approver from root: capability Authority {
    limit: Int64,

    function narrow(at_most: Int64) -> capability Approver
    authority { result derives_from Self }
    effects { pure }
    ensures { result.limit <= limit }
    {
        return Self with { limit = min(at_most, limit) }
    }
}

public function appoint(root: borrow capability Authority, limit: Int64) -> capability Approver
authority { result derives_from root }
effects { pure }
ensures { result.limit == limit }
{
    return Approver { root = root.share(), limit }
}

public function approve(approver: borrow capability Approver, cents: Int64) -> Bool
effects { pure }
requires { cents > 0 }
{
    return cents <= approver.limit
}

test "a narrowed approver approves less" (root: capability Authority) {
    let approver = appoint(root, 500)
    let small = approver.narrow(100)
    approve(approver, 300) && !approve(small, 300) && small.limit == 100
}
```)

And, in another module, what is rejected:

```bone
module desk

use approval.Approver

function widen(approver: borrow capability Approver) -> capability Approver
authority { result derives_from approver }
effects { pure }
{
    return approver with { limit = 1_000_000 }
}
```

```text
desk.bone:9:12: error[BONE-AUTHORITY-002]: capability approval::Approver is built only in module approval; call a function of that module
```

The message is the literal's (@capabilities), located at the left side of `with`.

Capability operations may carry `requires` and `ensures` clauses, which are checked around every call, including calls served by the host.

#listing([An interface, a function written against it, and an implementation of it in Bone.], ```bone
module clocks

capability Clock {
    function now() -> Int64 effects { clock.read<Self> }
    ensures { result >= 0 }
}

capability FixedClock: Clock {
    function now() -> Int64 effects { pure } {
        return 1_700_000_000
    }
}

function elapsed(clock: borrow capability Clock, start: Int64) -> Int64
effects { clock.read<clock> }
{
    return clock.now() - start
}

function fixed_elapsed(start: Int64) -> Int64 effects { pure } {
    let clock = FixedClock {}
    return elapsed(clock, start)
}
```)

*`Authority`.* The prelude's `Authority` (@prelude) is the program's own authority, for capabilities that have no counterpart in the host. It grants no host operation. An entry point may take one, which the host supplies with no option (@host), and so may a test (@tests). Its one operation, `share`, returns another `Authority` that derives from its receiver, so a function can give one away and keep its own. A capability whose source is an `Authority` is a _logical permission_: holding it is what a function needs, as a parameter shows, and since it is built only in its module from an `Authority`, every one derives from what the entry point or a test received. No capability implements `Authority`: one that names it after its colon is `BONE-AUTHORITY-003`. Decided by the owner on 2026-12-19.

#listing([A logical permission. Only `approval` builds an `Approver`, and only from an `Authority`; `approve` is callable only by a holder.], ```bone
module approval

public capability Approver from root: capability Authority {}

public function appoint(root: borrow capability Authority) -> capability Approver
authority { result derives_from root }
effects { pure }
{
    return Approver { root = root.share() }
}

public function approve(approver: borrow capability Approver, cents: Int64) -> Bool effects { pure } {
    return cents > 0
}

test "an approver approves" (root: capability Authority) {
    let approver = appoint(root)
    approve(approver, 5)
}
```)

== Capability interfaces <interfaces>

`capability FixedClock: Clock { … }` declares that `FixedClock` implements the interface `Clock`. Decided with the owner on 2026-12-14; there is no new keyword, and the handler mechanism this replaces is removed (Appendix B).

- *Conformance.* The implementation provides every operation of the interface, by name, with the same parameter types, modes and result type, and with a body (`BONE-TYPE-023`). Parameters bind by position, so their names may differ. It may have further operations, which only a caller that knows the implementation can call. The name after the colon must be an interface: a capability that has no source, implements no interface and whose operations have no bodies (@capabilities); `BONE-RESOLVE-007` when it names no capability, `BONE-TYPE-023` when it names one that is not an interface, and `BONE-AUTHORITY-003` when it names `Authority`.
- *Substitution.* A parameter, field or result of type `capability Clock` accepts a `Clock` the host supplies or any capability that implements `Clock`. Nothing else converts: one implementation does not stand in for another.
- *Effects.* An implementation's operation may declare fewer effects than the interface's, never more (`BONE-EFFECT-011`). Both rows are compared with `Self` standing for the implementing capability and the parameters matched by position. A call through the interface is charged the interface's row: `elapsed` above performs `clock.read<clock>` whichever implementation it is given.
- *Contracts.* The interface's `requires`, `ensures` and `fails` bind every implementation, as a trait's clauses bind its implementations (@abstraction-contracts). They are checked at whichever implementation a call reaches, before the implementation's own. An implementation may add `ensures` and `fails` lines, which a caller that knows the implementation can rely on, but not `requires` (`BONE-PARSE-019`).
- *Dispatch.* A capability value carries the capability it was built as, and a call through an interface runs that capability's operation, decided at run time. A capability the host supplied runs the host's operation (@wasm).

The host recognizes its capabilities by type (@host). A Bone implementation of `Console` is an ordinary capability of the program: it can be passed wherever a `Console` is expected, and `bone run` never supplies one.

#listing([Substituting behavior by passing a different capability. `chatter` is written once, against `Console`.], ```bone
module quiet

capability QuietConsole: Console {
    function write(value: Text) -> () effects { pure } {
        return ()
    }
}

function chatter(console: borrow capability Console) -> ()
effects { console.write<console> }
{
    console.write("loud\n")
}

@entry
public function launch(console: capability Console) -> () effects { console.write<console> } {
    let quiet = QuietConsole {}
    chatter(quiet)
    chatter(console)
}
```)

== Restricting and returning capabilities <wrappers>

A capability wrapper is built from exactly one source capability, named after `from`; its operations are Bone code that uses the source. It restricts authority without inventing any: `Self` effects of the wrapper count as effects on the source it was built from. A wrapper may implement an interface, `capability ReadOnlyFiles: ReadFiles from source: capability Files { … }`, or none, `capability Logged from source: capability Files { … }`. The source may be given as the interface's type, in which case any implementation of it may be passed. Since a wrapper is built only in its own module (@capabilities), importing it grants its name, not the power to wrap a capability in it: a module that holds a `Files` and needs a `ReadOnlyFiles` calls `restrict` below.

A function that returns a capability states where it comes from with `authority { result derives_from p }`, and the checker verifies that the returned value derives from exactly that parameter: its sources (@mutation) are `p` alone (`BONE-AUTHORITY-001`). An operation of a wrapper declared `derives_from Self` returns a value whose sources are the wrapper's source alone. Decided by the owner on 2026-12-20.

A function that returns a capability without an `authority` clause returns one that derives from nothing: the checker verifies that the returned value has no sources (`BONE-AUTHORITY-001`), and a call of it has none (@mutation), so `fixed()` in @capabilities hands out a `FixedClock` whose operations can be called. An operation that returns a capability without `derives_from Self` follows the same rule: the value it returns must have no sources (`BONE-AUTHORITY-001`), so it cannot hand out its wrapper's source, and a call of it has none. An operation is called, or taken as a value, only on a capability whose sources are known (`BONE-TYPE-015`): not on one read from a field of a record or enum, nor on one returned by a call of a function value, nor on one in a tuple that a call returns. Decided by the owner on 2026-12-23.

A function or operation may return a function value that carries authority (@value-semantics) in the same way: its result type is a function type, it declares `authority { result derives_from p }`, and the value it returns has the sources `p` alone (`BONE-AUTHORITY-001`). The row of the result type names the effects on `p`, on `Self` for `derives_from Self`, and on no other capability (`BONE-EFFECT-010`); a call names them in the caller's terms, as it does its own row (@rows), and its result carries authority, so its argument for `p` is a capability whose sources are known (`BONE-TYPE-015`). A function whose result is a function type and that has no `authority` clause returns a value that carries none: returning one that does is `BONE-AUTHORITY-001`. Taking an operation as a value, or capturing, from a `borrow` parameter is `BONE-OWNERSHIP-006` unless it is written as the argument for a `borrow` parameter, so the `p` of such a function is a by-value parameter. Decided by the owner on 2026-12-25.

#listing([A writer that keeps its prefix. `main`'s row shows what `say` does with `console`.], ```bone
module prefixes

function prefixed(console: capability Console, prefix: Text) -> function(Text) -> () effects { console.write<console> }
authority { result derives_from console }
effects { pure }
{
    return function(line: Text) -> () { console.write(prefix + line + "\n") }
}

@entry
public function main(console: capability Console) -> () effects { console.write<console> } {
    let say = prefixed(console, "> ")
    say("one")
    say("two")
}
```)

*Minting and narrowing.* A function or operation whose result is `capability C` gives out a `C`. It _narrows_ when its `authority` clause names a parameter of type `capability C`, or `Self` in an operation of `C` or of a capability that implements the interface `C`: what it gives out has the type of what it derives from, and its `ensures` says how it is weaker, `result.limit <= limit`, with `requires` saying what may be asked. Every other function or operation that gives out a `C` _mints_ one: from a capability of another type, as `restrict` below builds a `ReadOnlyFiles` from a `Files` and `appoint` (@capabilities) an `Approver` from an `Authority`, or from nothing. Minting a wrapper is the other way to narrow: fewer operations instead of smaller data, and a wrapper of a narrowed value narrows further. A narrowing declared in an interface binds every implementation (@interfaces), so an implementation's operation that returns the interface's type derived from `Self` narrows too. Nothing else about either is special: their contracts are checked on every call, so a narrowing that gives out more than its `ensures` allows stops the program with `BONE-RUNTIME-ENSURE-VIOLATION`; and one with no `ensures` would narrow nothing that is checked, so one whose capability has data fields states an `ensures` block (@vacuity). `bone diff` reports both (@bone-diff). Decided by the owner on 2026-12-25.

#listing([A read-only view of a file capability, as an implementation of a read-only interface.], ```bone
module files

capability Files {
    function read(path: Text) -> Text effects { filesystem.read<Self> }
    function write(path: Text, data: Text) -> () effects { filesystem.write<Self> }
}

capability ReadFiles {
    function read(path: Text) -> Text effects { filesystem.read<Self> }
}

capability ReadOnlyFiles: ReadFiles from source: capability Files {
    function read(path: Text) -> Text effects { filesystem.read<Self> } {
        return source.read(path)
    }
}

function restrict(files: capability Files) -> capability ReadOnlyFiles
authority { result derives_from files }
effects { pure }
{
    return ReadOnlyFiles { source = files }
}
```)

== Callbacks and the effect-row parameter <callbacks>

A function type is written `function(A, B) -> R effects { … }`. A function may take one effect-row parameter, `<effects E>`, use it in the rows of its callback parameters, and include it in its own row; a call infers `E` from the callbacks it passes. A trait method, an implementation method and a capability operation take none (@generics). Decided by the owner on 2026-12-20.

#listing([An effect-polymorphic higher-order function.], ```bone
module callbacks

function apply<effects E>(f: function(Int64) -> Int64 effects E, x: Int64) -> Int64
effects { E }
{
    return f(x)
}

function increment(x: Int64) -> Int64 effects { pure } {
    return x + 1
}

test "apply passes the argument" apply(increment, 2) == 3
```)

The row parameter can carry every effect: `panic`, `diverge`, `fails<E>` and effects on capabilities. A call through a callback with an open row is written without `try` (Chapter 7). A call infers `E` in the caller's terms: for each function value it passes for a parameter whose type's row is `E`, the effects a direct call of that value would perform in the caller. So `each(lines, console.write)` infers `console.write<console>`, which the caller's row must contain (`BONE-EFFECT-002`), and `each(lines, files.read)` where `files` is a `ReadOnlyFiles` restricted from a parameter `source` infers `filesystem.read<source>` (@mutation). Inside the callee `E` names no capability: the callee performs `E` when it calls the callback and knows nothing more about it. A function value whose effects are on its own parameters, such as a function given for `function(borrow capability Console, Text) -> () effects E`, has effects the caller cannot name, and is `BONE-EFFECT-007`. So is any function, bound operation or lambda given for a type whose row is `E` other than as the argument of a call, whatever its effects, `panic`, `diverge` and `fails<E>` among them, such as one assigned to a local of that type in the callee, since no call infers `E` there; a value whose type's row is already `E`, such as the callee's callback or a copy of it, is not given for it. Decided by the owner on 2026-12-24.

The row of a function type names no capability: an effect on a capability in it is `BONE-EFFECT-010`, except in the result type of a function that declares what its result derives from (@wrappers). So a function value whose effects are on a capability is given only for a type whose row is an effect-row parameter. So is a function value that carries authority (@value-semantics), whatever its row, `pure` included: given for any other function type it is `BONE-EFFECT-007`, since only the code that holds it keeps track of what it carries. Decided by the owner on 2026-12-25.

- *Inside the callee* a value whose type's row is `E` is a function value (@value-semantics): it may be copied and called any number of times. It cannot leave the call: `E` occurs in no result type, no type argument and no field, and not in the type of an `inout` parameter (`BONE-EFFECT-008`), whose value is written back to the caller.
- *In the caller* a bound operation, or a lambda that carries authority, is passed as any value is: for a by-value parameter it moves its capability, and for a `borrow` parameter it borrows it for the call (@value-semantics), so a callback that the callee only calls is declared `borrow`, and the caller keeps its capability. A lambda written as the argument for a `borrow` parameter borrows what it captures (@lambdas).
- *Boundaries.* A function type holds nothing (@boundaries): a callee given `console.write` does not hold `Console`, and the caller, which wrote the bound operation, does.

Decided by the owner on 2026-12-23.

#listing([A callback that writes. `each` is written once, for any effects; `main`'s row shows what it does with `console`.], ```bone
module lines

function each<effects E>(lines: List<Text>, write: borrow function(Text) -> () effects E) -> ()
effects { E }
{
    for line in lines {
        write(line + "\n")
    }
}

@entry
public function main(console: capability Console) -> () effects { console.write<console> } {
    each(["one", "two"], console.write)
    console.write("done\n")
}
```)

#listing([A lambda that captures a borrowed capability, for a callback the callee only calls.], ```bone
module report

function each<effects E>(lines: List<Text>, write: borrow function(Text) -> () effects E) -> ()
effects { E }
{
    for line in lines {
        write(line)
    }
}

function indented(console: borrow capability Console, lines: List<Text>) -> ()
effects { console.write<console> }
{
    each(lines, function(line: Text) -> () { console.write("    " + line + "\n") })
    console.write("end\n")
}
```)

== Lambdas <lambdas>

A _lambda_ is an expression whose value is a function. It is written like a function declaration without a name, type parameters or contract clauses: a parameter list with types and modes, a result type, an optional `effects` clause, and a body. Decided by the owner on 2026-12-14.

#listing([Lambdas passed to the prelude's list functions, and one stored in a record.], ```bone
module lambdas

record Scaler {
    apply: function(Int64) -> Int64 effects { pure },
}

function scaled(values: List<Int64>, factor: Int64) -> List<Int64> effects { pure } {
    return map(values, function(value: Int64) -> Int64 { value * factor })
}

function scaler(factor: Int64) -> Scaler effects { pure } {
    return Scaler { apply = function(value: Int64) -> Int64 { value * factor } }
}

test "lambdas capture values" {
    var factor = 3
    let triple = scaler(factor)
    factor = 10
    let positives = filter([3, -1, 4], function(x: Int64) -> Bool { x > 0 })
    let by_length = sort_by(["ccc", "a", "bb"], function(a: Text, b: Text) -> Bool {
        length(a) < length(b)
    })
    let captured = triple.apply(2) == 6 && scaled([1, 2], factor) == [10, 20]
    captured && positives == [3, 4] && by_length == ["a", "bb", "ccc"]
}
```)

*Syntax.* `function` followed by `(` where an expression is expected begins a lambda. Every parameter has a type, and the result type is required. `effects { … }` may follow the result type. A lambda has no name, and `function name(` inside a body is `BONE-PARSE-033`. A lambda has no `authority`, `requires`, `ensures`, `fails` or `decreases` clause (`BONE-PARSE-033`); a function that needs a contract is declared with a name. Parameter modes are those of a function type: by value, `borrow` and `inout`.

*Type.* The type of a lambda is `function(P1, …) -> R effects { row }`, with the parameter types and modes and the result type written in the lambda, and its row (below). A lambda is accepted wherever a value of a function type is expected, under the rule for function values: its row MUST be contained in the expected row (`BONE-EFFECT-006`), unless the expected row is an effect-row parameter, which the lambda's row then determines (@callbacks). Parameter types, modes and result type MUST match the expected type exactly. A `let` or `var` without a type annotation takes the type of the lambda it is given, whose row may still be inferred, so a `var` that is later assigned a different lambda is declared with its function type.

*Body.* The body is a function body. `return` ends the lambda, not the function around it. `break` and `continue` cannot leave the lambda. `try` and `fail` make the lambda fail, as they would a function (Chapter 7). `old` and `result` are not available in a lambda, even when the lambda is written in an `ensures` clause (`BONE-CONTRACT-003`).

*Capture.* A lambda may use the parameters and locals of the bodies that enclose it: the function's, an enclosing lambda's, loop variables and `match` bindings. Each such name is _captured_.

- The value of a captured name is copied when the lambda expression is evaluated. Later changes to a `var` or an `inout` parameter that was captured do not reach the lambda, and the lambda cannot change it. Capture is the same as `let copy = name` written just before the lambda.
- A captured name is immutable inside the lambda. Assigning to it is `BONE-TYPE-025`, and passing it as an `inout` argument is `BONE-OWNERSHIP-004`.
- A lambda may capture a capability, a bound operation or a value that holds one, and then carries authority (@value-semantics). Capture uses the value as `let copy = name` written just before the lambda would: it moves it into the lambda, so a later use of the name is `BONE-OWNERSHIP-001`, and capturing it from a `borrow` or `inout` parameter, or capturing `Self` or a wrapper's source in an operation (@capabilities), is `BONE-OWNERSHIP-006`. The one exception is a lambda written as the argument for a `borrow` parameter: it borrows what it captures for the call, as a bound operation written there borrows its capability (@value-semantics), and it may capture a `borrow` parameter, `Self` or the source.
- Inside the lambda's body, a capability, a bound operation or a value that holds one that it captured is used as a `borrow` parameter is, since every call of the lambda borrows it (@value-semantics): its operations can be called and it can be passed `borrow`, but moving it out, `let taken = console` included, is `BONE-OWNERSHIP-006`. Decided by the owner on 2026-12-25.
- A lambda's row is that of its body, with the effects on what it captured named in the terms of the function that creates it, as a direct call there would name them (@mutation): a lambda that captures `console` and writes performs `console.write<console>`, one that captures a `ReadOnlyFiles` restricted from a parameter `source` performs `filesystem.read<source>`, and in an operation an effect on the source or on `Self` is on `Self`.
- A lambda's parameters and result cannot be or hold a capability or a bound operation (`BONE-TYPE-042`).
- A loop variable is a fresh binding in each iteration, so a lambda created in a `for` loop captures that iteration's value.
- A lambda inside a generic function may use its type parameters. A lambda has no type parameters of its own.

*Effects.* A lambda without an `effects` clause has its row inferred from its body, as a private function does (@rows). A lambda with an `effects` clause has exactly that row, and its body MUST stay within it (`BONE-EFFECT-002`). The clause names the effects on what the lambda captures in the terms of the function that creates it, as its inferred row does, so it may name that function's parameters: `function(line: Text) -> () effects { console.write<console> } { console.write(line) }`, written in a function whose parameter is `console`. Decided by the owner on 2026-12-25. Evaluating a lambda expression has no effect. Only calling it does.

*Values.* A lambda that carries no authority is a function value (@value-semantics): data that can be copied, stored in a record or tuple field, passed and returned, and called any number of times. A lambda that carries authority is move-only, as a bound operation is: it can be held in a local or a tuple, moved, passed for a parameter whose type's row is an effect-row parameter (@callbacks), by value or `borrow`, and returned by a function that says what it derives from (@wrappers); every call of it borrows it. It is never given for any other function type, a parameter's, a field's or a local's declared type (`BONE-EFFECT-007`), and so never stored in a record or enum field. Decided by the owner on 2026-12-25. It has no equality, and it is not a type argument (@generics), so it cannot be an element of a list or a map (`BONE-TYPE-032`). Two evaluations of one lambda expression give two values with no identity to tell them apart.

*Contracts.* A lambda may be written in a predicate (@purity). Creating it is pure, and a call that receives it is charged the lambda's row, as with any function value. So `ensures { sort_by(result, function(a: Int64, b: Int64) -> Bool { a < b }) == result }` is allowed, because `sort_by` with that lambda has the empty row.

*Recursion.* A lambda is a node of the call graph of its own. Lambdas that call each other in a cycle with no function on it need `diverge` on the function that contains them, and at run time a lambda passes on the measure of its cycle's most recent activation (@recursion).

*Execution.* Evaluating a lambda copies its captured values in the order they first occur in its body. Calling a lambda is a call. It counts toward the call depth and is charged like a call of a named function (@wasm).

#status-table((
  ([Lambda expressions; capture by value; inferred or written rows], [Implemented]),
  ([Capturing capabilities; returning a function value that carries authority], [Implemented]),
))

== What the capability model guarantees

- Code cannot perform a host operation without holding the capability for it, and every capability that holds authority derives from what the entry point or a test received: a host capability or an `Authority`.
- Every public signature shows the effects a call may have, the capability each one is performed on, and what a returned capability or function value derives from (@wrappers). Pure code cannot log, read a clock or consult configuration.
- Imports grant names, never authority: importing a capability grants its name and the reading of its data, not the power to build or copy one (@capabilities). There is no hidden clock, locale, environment or global state.
- Contracts, including those of narrowings and mintings (@wrappers) and those on capability operations, are checked on every call.
- No declaration outside a capability's boundary holds it (@boundaries). The compiler checks this for every path through the program, without running it, and `bone contracts --authority` lists, per capability, where it may be held, where it is, and what mints and narrows it (@contracts-authority).

It does not promise:

- That code outside a boundary cannot _cause_ the capability's operations to run: a holder may expose them through a wrapper, an interface, a callback or a function value it returns, and the boundary makes the holder's code the place to review.
- More about the data on a capability than its contracts state: a narrowing or minting of a capability with data fields states an `ensures` block (@vacuity), and only what it states is checked. Decided by the owner on 2026-12-25.
- Cumulative limits. Capabilities are immutable, so a limit holds per call; a budget across calls is state, which belongs to a host capability.
- Anything about a permission typed as an interface: any capability can implement one. A permission meant to be unforgeable is a concrete capability with a source.

Decided by the owner on 2026-12-19.

#status-table((
  ([Effect rows, `pure`, `panic`, `diverge`, capability-parameterized effects], [Implemented]),
  ([`fails<E>`], [Implemented]),
  ([Declared public rows, inferred private rows], [Implemented]),
  ([Capabilities, host and Bone operations, contracts on operations], [Implemented]),
  ([Capability interfaces, implementations in Bone, dynamic dispatch], [Implemented]),
  ([Wrappers (`from`), with or without an interface; `authority { result derives_from p }`], [Implemented]),
  ([Capabilities built only in the module that declares them (`BONE-AUTHORITY-002`)], [Implemented]),
  ([`Authority`; logical permissions; a test's `Authority` parameter], [Implemented]),
  ([Data fields on capabilities; `with` on a capability; `Self` as a value], [Implemented]),
  ([Exact `handle … with` handlers], [Removed (Appendix B)]),
  ([One effect-row parameter (`panic`, `diverge`, `fails<E>`)], [Implemented]),
  ([Row parameter carrying capability effects; bound operations as callbacks], [Implemented]),
))

= Failure <failure>

A program can stop doing what it was doing in three different ways, and Bone keeps them apart:

- *Failure* is an expected outcome that the caller can handle: an overdrawn account, a missing key, a rejected request. It is an effect, declared as `fails<E>`.
- *Defects* are bugs: a `panic`, a violated contract or refinement, overflow, division by zero, a list index out of range, a missing map key, an exhausted limit. They cannot be handled; the program reports and stops.
- *Absence* is not an error at all. A value that may be missing has type `Option<T>`, an ordinary enum (@option).

== Declaring failure

A function that can fail lists `fails<E>` in its row and returns its real result type. A function may list several error types, `effects { fails<ParseError>, fails<Rejected> }`; there is no wrapper type to unify them. Like `panic` and `diverge`, `fails<E>` needs no capability. A function that can fail is not `pure`.

- *Error types.* `E` is concrete data that can be copied: `Int64`, `Bool`, `Text`, `()`, tuples, lists, maps, and records, enums, distinct and refined types built from those, including instances of generic types such as `Option<Int64>`. It MUST NOT hold a function or a capability or mention a type parameter (`BONE-FAIL-009`), so every error a program can raise has a type known when it is compiled. In practice it is an enum. Two `fails` atoms are the same effect exactly when their error types are the same type.
- *The declared row is the contract.* A function may declare `fails<E>` and never fail; its callers still write `try`.
- *Inference.* The errors of a private function without an `effects` clause are inferred from its body and its guards: the types it `fail`s with, the types of the errors of its `fails` guard lines (@failure-contracts), and those its `try` calls let propagate. Functions that call each other in a cycle are inferred together; a `recover` block inside such a group on a call into it is rejected (`BONE-FAIL-010`) until the callee declares its effects.
- *Where it appears.* Function types (`function(Text) -> Int64 effects { fails<ParseError> }`), capability operations with a body, and trait and implementation methods may declare `fails<E>`, and so may an entry point, whatever its parameters (@unhandled). A generic function's effect-row parameter carries it through callbacks.

== Raising: `fail`

`fail e` ends the current function with the error `e`, whose type MUST be one of the function's declared error types (`BONE-FAIL-004`). It is a statement, like `return` and `panic`, and may appear wherever `return` may, including a `require … else` block. It is not allowed in a predicate (@purity). A guard line of a `fails` block raises an error the same way, on entry (@failure-contracts). A test has no row, so `fail` in a test may raise any error type.

== Calling: `try` <calling-try>

Every call to something whose row contains `fails<…>` is written `try f(…)` (`BONE-FAIL-001` when the marker is missing); a call that cannot fail MUST NOT be marked (`BONE-FAIL-002`). The marker makes every place a function can end early visible when reading its body. Without a `recover` block the failure propagates: the caller ends with the same error and MUST itself declare `fails<E>` for it (`BONE-FAIL-003`).

- `try` is written directly before the call, which may be in parentheses, and binds to it alone: `try f(x) == 5` compares the result of `try f(x)`. Besides a call, the operand may be a record update of a refined type that names an error (@record-update). Anything else after `try` is `BONE-PARSE-027`.
- `try` covers the outermost operation of its operand only, the call or update written last: in `try load(id) with { balance = 0 }` it covers the update, and `load(id)`, if it can fail, needs its own `try`, as in `try (try load(id)) with { balance = 0 }`. Decided by the owner on 2026-12-14.
- The operands of the call are evaluated first and are not covered: a call that can fail among them needs its own `try`, and its failure is never taken by the outer call's `recover` block.
- A call in a context that must be pure --- a contract or refinement predicate, a `match` or `recover` guard, a loop clause, the body of a quantifier --- cannot fail at all (`BONE-FAIL-008`).
- Constructing a refined type that names an error, `try Cents(x)`, is a call that can fail (@refined), and so is updating one, `try account with { … }` (@record-update).
- A call through a callback whose type has an open effect row (`function(Int64) -> Int64 effects R`) names no error type. Whatever `R` stands for is already in the calling function's row, so the call is written without `try` and a failure passes through it. This is the one place a function can end early without a marker; the call that supplies the failing callback, `try apply(risky, 2)`, is marked as usual.
- When a call fails, its `inout` arguments are left as they were before the call: a failed call has no effect on the caller's values. Effects already performed through capabilities are not undone.

== Recovering: `recover` <recover>

`try f(…) recover { arms }` handles the failure. Without a success arm (below), each arm either produces a value of the call's result type, which becomes the value of the whole expression, or leaves the function with `return`, `fail`, `panic`, `break` or `continue` (`BONE-FAIL-006` otherwise). A block needs at least one arm (`BONE-PARSE-027`). To keep an outcome as data, recover into an ordinary enum of your own with a success arm; no compiler-known result type is involved.

A call can fail with several unrelated types, so each error arm's pattern concerns exactly one of them, chosen by its shape:

#spec-table(
  (1.3fr, 2.2fr),
  ([Pattern], [Concerns]),
  (
    ([`frozen`, `overdrawn(short)`], [The error enum that has that variant.]),
    ([`Rejected { code = c }`], [The error record of that name.]),
    ([`true`, `(left, right)`], [The `Bool` or tuple error type.]),
    ([`-1`, `"timeout"`], [The `Int64` or `Text` error type.]),
    ([`AccountError`, `Int64`, `Text`, `()`], [A type test, by name: every error of that type; nothing is bound.]),
    ([`other: AccountError`, `message: Text`, `missing: Option<Int64>`], [The error type written in full: every error of that type, bound to the name.]),
    ([`_`], [The call's only error type; rejected when there are several.]),
    ([`value: Int64`, `Int64`; `nothing: ()`, `()`], [When the type is the call's result type: the success arm, which takes the result of a call that returned.]),
  ),
)

- A pattern that fits none of the call's error types, or more than one (a variant name two error enums share, a name that is a variant of one error type and the name of another, or a bare type name with two instances of one generic type such as `fails<Option<Int64>>, fails<Option<Text>>`), is `BONE-FAIL-007`. A name that is both a variant of an enum and that enum's own name is the variant.
- *Whole-error bindings.* `name: Type => …` matches every error of that type not matched by an earlier arm and binds it, so re-raising the rest of an enum is one arm (`other: InventoryError => { fail other }`) and an `Int64` or `Text` error can be read (`message: Text => …`). The type is written in full and compared exactly, so tuples, `()` and instances of generic types can be named, and two instances of one generic type are told apart. A bare name never binds. `_: Type` matches the same errors and binds nothing: `_` is never a name that can be read, whether it comes from a pattern, a `let`, a parameter or a `recover` arm (`BONE-RESOLVE-002`). The bound value MUST be data (`BONE-TYPE-028`); the binding may have the name of a variant of the enum and is still a binding. A type that is neither one of the call's error types nor its result type is `BONE-FAIL-007`.
- *The success arm.* An arm that names the call's result type --- `name: Type` with the exact type, the bare type name, or `()` for a unit result --- takes the value of a call that returned: `value: Int64 => …` binds it, `Int64 => …` ignores it. Destructuring patterns and `_` are always about errors. When a success arm is present, every arm, success and error, produces one common type, decided as in `match` (the type the context expects, else the type of the first arm that has one), and that is the type of the whole expression (`BONE-FAIL-006` on a mismatch). Arms that leave the function do not constrain it; if every arm leaves, the expression has the never type. The success arm may appear anywhere among the arms; there is at most one (a second is `BONE-MATCH-001`), and it MUST NOT have a guard (`BONE-FAIL-012`). A result that cannot be bound (a capability) can only be taken by its bare type name.
- *Ambiguity.* If the call's result type is also one of its error types, an arm naming that type, with or without a binding, is `BONE-FAIL-011`: give the error a type of its own. A bare name that names the result type and also fits an error type another way (a variant of an error enum with that name, another instance of the same generic type) is `BONE-FAIL-007`; `name: Type` says which type is meant, and `variant()` names the variant.
- Arms are tried in order and may have guards; a guarded arm does not count toward exhaustiveness, and an arm no error can reach is `BONE-MATCH-001`. An unguarded whole-error binding completes its type.
- The arms MUST be exhaustive for every error type they mention (`BONE-FAIL-005`); an error type no arm mentions propagates, with or without a success arm. To recover from one variant of an enum and pass the others on, a whole-error binding re-raises the rest with `fail`.
- Arms, like the lines of a `fails` block, are separated by a newline or a comma (`BONE-PARSE-001` otherwise). As in `match`, a line that begins with `(`, including `() =>`, or with `-` starts a new arm.

#listing([`bank/accounts.bone`: declaring, raising, stating and propagating failure.], ```bone
module bank.accounts

public enum AccountError {
    overdrawn(short: Int64),
    frozen,
}

public record Account {
    balance: Int64,
    frozen: Bool,
}

/// Takes amount out of the account and returns the new balance.
public function withdraw(account: inout Account, amount: Int64) -> Int64
effects { fails<AccountError> }
requires { amount > 0 }
ensures { account.balance == old(account.balance) - amount }
fails {
    AccountError.frozen when account.frozen
    AccountError.overdrawn(amount - account.balance) when account.balance < amount
}
{
    account.balance -= amount
    return account.balance
}

/// Takes the same amount out twice; either failure propagates.
public function withdraw_twice(account: inout Account, amount: Int64) -> Int64
effects { fails<AccountError> }
requires { amount > 0 }
{
    try withdraw(inout account, amount)
    return try withdraw(inout account, amount)
}

test "a withdrawal lowers the balance" {
    var account = Account { balance = 100, frozen = false }
    try withdraw(inout account, 30) == 70 && account.balance == 70
}

test "a failed call leaves its inout argument unchanged" {
    var account = Account { balance = 50, frozen = false }
    let short = try withdraw_twice(inout account, 30) recover {
        overdrawn(short) => short
        frozen => 0
    }
    short == 10 && account.balance == 50
}
```) <failure-listing>

#listing([`bank/main.bone`: recovering. `bone run bank` prints `short` and exits with status 3.], ```bone
module bank.main

use bank.accounts.Account
use bank.accounts.withdraw

@entry
public function launch(console: capability Console) -> Int64
effects { console.write<console> }
{
    var account = Account { balance = 20, frozen = false }
    let remaining = try withdraw(inout account, 50) recover {
        frozen => 0
        overdrawn(short) => {
            console.write("short\n")
            return 3
        }
    }
    if remaining == 0 { console.write("empty\n") }
    return 0
}
```)

#listing([Several error types: guards and a pattern line, variant patterns, type tests, re-raising the rest of an enum, and a success arm.], ```bone
module inventory

public enum InventoryError {
    unknown(sku: Int64),
    out_of_stock(sku: Int64),
}

public record Rejected {
    code: Int64,
}

function reserve(sku: Int64, count: Int64) -> Int64
effects { fails<InventoryError>, fails<Rejected> }
requires { count > 0 }
fails {
    InventoryError.unknown(sku) when sku <= 0
    Rejected { code = 413 } when count > 100
    out_of_stock(_)
}
{
    if count > 10 { fail InventoryError.out_of_stock(sku) }
    return count
}

/// Reserves stock; an item out of stock or a rejected request reserves nothing.
public function reserve_or_zero(sku: Int64, count: Int64) -> Int64
effects { fails<InventoryError> }
requires { count > 0 }
{
    return try reserve(sku, count) recover {
        out_of_stock(_) => 0
        other: InventoryError => { fail other }
        Rejected => 0
    }
}

/// True when the whole request can be reserved.
public function available(sku: Int64, count: Int64) -> Bool
effects { pure }
requires { count > 0 }
{
    return try reserve(sku, count) recover {
        reserved: Int64 => reserved == count
        InventoryError => false
        Rejected => false
    }
}

test "a large request reserves nothing" try reserve_or_zero(7, 500) == 0
test "an item out of stock is not available" !available(7, 20)
test "an unknown item is passed on" {
    let reserved = try reserve_or_zero(0, 1) recover {
        InventoryError => -1
    }
    reserved == -1
}
```)

== Contracts on failure <failure-contracts>

`ensures` describes normal return only. A `fails { … }` block, after `ensures`, describes failure. It has two kinds of line:

- A *guard*, `error when condition`, says when the function fails and with what. The error is an expression written as after `fail`: a value of one of the function's declared error types (`BONE-FAIL-004` otherwise; `BONE-FAIL-009` for a type that cannot be an error type). With exactly one declared error type that type is expected, so the type arguments of a generic error may be left out. A type name alone is not a value (`BONE-TYPE-033`). A private function without an `effects` clause gains the type of a guard's error as it gains the type of a `fail` in its body.
- An *error pattern*, a line without `when`, as in the table above over the error types the function declares, says that the body may fail with an error that matches it. It is for failures whose cause is not a fact about the arguments, such as an error passed on from a call. A pattern line about a type the function does not declare, or a block on a function that cannot fail, is `BONE-FAIL-007`.
- A line is a pattern when it is exactly pattern-shaped (`true`, `false`, a parenthesized list, or a name optionally followed by one parenthesized or braced list) and has no `when`; every other line is a guard, and a guard without `when` is `BONE-PARSE-001`. The form of the Sol specification v0.3, `frozen when account.frozen`, is therefore a guard whose error is the unresolved name `frozen` (`BONE-RESOLVE-002`); the variant is written `AccountError.frozen`.
- A guard's condition and error are pure (@purity), read the state `requires` sees, and MUST NOT use `old(…)` or `result` (`BONE-PARSE-017`) or call anything that can fail (`BONE-FAIL-008`). The condition MUST have type `Bool`.
- When a `fails` block is present, every error the body raises, by `fail` or by a propagating `try`, MUST match one of its pattern lines. A guard's own error needs no pattern line and is never checked against them, so a block with only guards forbids the body to fail.
- A block needs at least one line (`BONE-PARSE-017`). Lines are separated by a newline or a comma; a new line that has a `when` starts the next guard even when it begins with `-`.
- Every declaration with a body may have a `fails` block: a function, a capability operation with a body, and an implementation method; so may a trait's method declaration, binding every implementation (@abstraction-contracts).

*Checking.* On every call the order is: `requires`; then the guards in written order, each condition and, if it holds, that guard's error; then the `old(…)` snapshots; then the body; then `ensures`. The first guard whose condition holds makes the function fail with its error: later guards are not evaluated, so a condition may rely on every earlier one being false, and no snapshot is taken, the body does not run, `ensures` is not checked and nothing is written back to `inout` arguments. A runtime error while evaluating a guard (a division by zero, overflow, a violated refinement while building the error) is that runtime error, on entry. When the body fails, `ensures` is skipped, nothing is written back, and the error is checked against the pattern lines. An error no line allows is a defect, not a failure: it cannot be recovered. It is reported with code `BONE-RUNTIME-FAILS-VIOLATION` and the message `fails contract was not satisfied: the function failed with an error that no line of its fails clause allows`, at the place the error was raised: the `fail` statement, or, for an error that came in through a `try`, the `fail` statement or guard line in the callee that raised it.

In the Sol specification v0.3 a conditioned line was checked against what the body did, so the body had to repeat each condition and every condition was evaluated on every call. A guard is the check itself, so the two violations about conditions ("returned although the condition held", "failed although it did not hold") cannot occur and no longer exist.

#listing([Guards are tried in order: the second condition divides by `units` only when the first is false.], ```bone
module pricing

public enum PriceError {
    no_units,
    expensive(average: Int64),
}

public function average(total: Int64, units: Int64) -> Int64
effects { fails<PriceError> }
requires { total >= 0 }
fails {
    PriceError.no_units when units == 0
    PriceError.expensive(total / units) when total / units > 100
}
{
    return total / units
}

test "no units" {
    try average(10, 0) recover {
        no_units => true
        expensive(_) => false
        Int64 => false
    }
}
```)

The contract view shows the `fails` atoms and the `fails` block, so a reader learns which errors a function produces and exactly when without opening the body.

== Unhandled failure <unhandled>

An entry point may declare `fails<E>`. A failure that reaches the host ends the run with the runtime error `BONE-RUNTIME-UNHANDLED-FAILURE` at the `fail` statement or guard line that raised it (for a guard, the start of its error), with the message `unhandled failure: ` followed by the error value. A test whose expression fails is a failed test, reported with the same location and message. The value is rendered as follows:

#spec-table(
  (1fr, 2.6fr),
  ([Value], [Rendering]),
  (
    ([`Int64`, `Bool`, `()`], [`42`, `-7`, `true`, `()`]),
    ([`Text`], [In double quotes, with `"`, `\`, line feed, carriage return and tab written `\"`, `\\`, `\n`, `\r`, `\t`, and every other code point below 32, and 127, written `\u{h}` in uppercase hexadecimal without leading zeros: `"\u{1B}[0m"`. Other bytes are written as they are, so a rendered text is a literal that reads back as the same text, and a terminal never receives a control sequence from a diagnostic. Decided by the owner on 2026-12-15.]),
    ([Tuple, record], [`(1, "a")`; `Rejected { code = 3, reason = "late" }`, `Empty {}`.]),
    ([Enum value], [`AccountError.frozen`, `AccountError.overdrawn(10)`; type arguments are not shown (`Option.some(3)`).]),
    ([Distinct or refined value], [`Cents(250)`.]),
    ([List, map], [`[1, 2]`, `[]`; `["a": 1, "b": 2]`, `[:]`, in insertion order.]),
  ),
)

The message is printed whole, however long the value's text (@runtime-errors).

== `Option` <option>

`Option<T>` is an ordinary generic enum in the standard prelude (@prelude), `enum Option<T> { none, some(value: T) }`, constructed as `Option.some(3)` and `Option.none` and matched like any other enum. Its type arguments are inferred like those of any generic constructor (@generics), and an `Option<Int64>` copies like an `Int64`. The host profile's `Configuration.read` returns `Option<Text>`.

#listing([`Option` is an ordinary enum.], ```bone
module lookup

function first_positive(a: Int64, b: Int64) -> Option<Int64> effects { pure } {
    if a > 0 { return Option.some(a) }
    if b > 0 { return Option.some(b) }
    return Option.none
}

function or_zero(value: Option<Int64>) -> Int64 effects { pure } {
    return match value {
        some(v) => v
        none => 0
    }
}

test "absence is a value" {
    or_zero(first_positive(-1, 4)) == 4 && first_positive(0, 0) == Option.none
}
```)

== Defects <defects>

A defect stops the program with a structured runtime error that names its cause and source location (@runtime-errors). Defects are never recovered and never declared with `fails`. The statements for stopping deliberately are:

- `panic "message"` stops with a message, printed whole, and adds `panic` to the function's row.
- `require condition else { … }` continues when the condition holds; otherwise it runs the block, which MUST NOT complete normally (it ends with `return`, `fail`, `panic`, `break` or `continue`).
- `unreachable` marks a point the author believes cannot be reached. It has the never type and adds nothing to the function's row; reaching it is a runtime error.

#listing([`require … else` and `panic`.], ```bone
module defects

function positive(value: Int64) -> Int64 effects { panic } {
    require value > 0 else { panic "value must be positive" }
    return value
}

function sign(value: Int64) -> Int64 effects { pure } {
    require value != 0 else { return 0 }
    return if value > 0 { 1 } else { 0 - 1 }
}
```)

== Failure raised by the host <host-failure>

A host operation may declare `fails<E>`. When the host raises an error, the call ends as if the operation's body had executed `fail e` at the call: `ensures` is not checked, the pattern lines of the `fails` block of the operation's interface, if it has one, are checked against the error, and the error propagates to the caller's `try` like any other. A failure that reaches the host is `BONE-RUNTIME-UNHANDLED-FAILURE` at the operation call (@unhandled). An error that is not of one of the operation's declared error types stops the run with `BONE-RUNTIME-TYPE-INVARIANT`. Decided by the owner on 2026-12-14.

An embedding host may provide an operation that is a bodyless member of a capability, is not generic, takes no `inout` parameter and has only effects on `Self` and `fails<E>` in its row, possibly none. Its parameters, result and error types are data the host can build: `Int64`, `Bool`, `Text`, `Bytes`, `()`, and tuples, lists, records and enums of those. Its result may also be a capability that derives from `Self`, which the host mints. A host that provides an operation for a root provides every operation of the root's capability that performs an effect the entry point declares on that root.

== Not in this version

A block that recovers from several calls at once; deriving the effect row from the `fails` block or the reverse. Turning a failed refinement into an error is done by the refined type itself, with `fails` and `try` (@refined); a construction without `try` stays a defect.

#status-table((
  ([`fails<E>`, `fail`, `try`, `recover`, `fails` guards and error patterns, unhandled-failure reporting], [Implemented]),
  ([Whole-error bindings and the success arm in `recover`], [Implemented]),
  ([Inferred errors for private functions], [Implemented]),
  ([`fails<E>` raised by the host], [Implemented]),
  ([Refined types that fail with an error when constructed with `try`], [Implemented]),
  ([Prelude `Option<T>` enum], [Implemented]),
  ([`panic`, `require … else`, runtime errors as defects], [Implemented]),
  ([`unreachable`], [Implemented]),
))

= Contracts

== Preconditions and postconditions <preconditions>

`requires { … }` lists conditions the caller MUST establish; `ensures { … }` lists conditions the function guarantees on normal return. Conditions are separated by newlines or commas, and each MUST have type `Bool`. Each is resolved on its own in the scope of the signature: parameters and other declarations are visible, the body's locals are not.

In `ensures`, `result` is the returned value, an `inout` parameter has its final value, and `old(e)` is the value of `e` on entry. Each `old(e)` is evaluated once, on entry, after the preconditions have passed, so `e` may mention only names that exist then: parameters, declarations and names `e` binds itself. A name the condition binds outside `old(…)`, by a quantifier, a `let` in a block or a `match` arm, does not exist on entry (`BONE-CONTRACT-003`): write `old(pair).0`, not `old(a)` after `let (a, b) = pair`. `old` is allowed only in `ensures` and does not nest.

A declaration has at most one `requires` and one `ensures` block (`BONE-PARSE-008`). A block holds any number of conditions, one per line, which are checked in the order written, and a violation names the condition that was false. One block per clause gives `bone contracts` and `bone diff` one place to read each kind of condition. Decided by the owner on 2026-12-15.

A block holds at least one condition (`BONE-PARSE-017`). Instead of a block, `ensures nothing` says that the function guarantees nothing beyond its types, its effects and its write set (@write-sets): it is a clause with no condition, shown by `bone contracts` and compared by `bone diff` like any other, and `nothing` has this meaning only directly after `ensures` or `writes` (@write-sets). A public top-level function MUST have an `ensures` clause, a block or `ensures nothing`, when its result type is not `()` or it has an `inout` parameter, unless it is the entry point (@entry), whose result is the exit status: a missing clause is `BONE-CONTRACT-008`, at the function's name, with the message `public function f states no ensures: write ensures { … } or ensures nothing`. Any other declaration may state `ensures nothing`, and need not state an `ensures` clause. So a reader of the contract view knows, for every public function, whether it promises something about its result, and a function that promises nothing says so where a reviewer sees it. Decided by the owner on 2026-12-25.

== What a function writes <write-sets>

A function's _write set_ says which parts of its `inout` parameters it may change. It is written `writes { … }` after the function's `effects` clause, a list of paths separated by commas or newlines, each the name of an `inout` parameter followed by any number of field names and tuple element numbers: `writes { e.globals, e.global_ids, out }`. A block holds at least one path (`BONE-PARSE-017`). Instead of a block, `writes nothing` declares a write set with no path, as `ensures nothing` states no condition (@preconditions): it is a `writes` clause like any other, and `nothing` has this meaning only directly after `writes` or `ensures`. Decided by the owner on 2026-12-25. A path that does not start with an `inout` parameter, or names a field or element its type does not have, a path given twice, and a path that is a part of another path of the clause, as `e.failures.pending` is of `e.failures`, are `BONE-CONTRACT-013`, at the path.

*Meaning.* When the function returns normally, every part of an `inout` parameter that no path covers has the value it had on entry. A path covers its own part and every part inside it, so `writes { e }` allows every change to `e`, and an `inout` parameter that no path starts with is unchanged. In `ensures`, a part the write set does not cover equals its `old` value without a condition saying so.

*What a body writes.* A body _writes_ these paths, the _inferred_ write set:

- an assignment or compound assignment to a place rooted in an `inout` parameter writes the place's path up to its first step that is not a field or a tuple element: `e.globals += [g]` writes `e.globals`, `e.helpers.maps[key].count = 1` writes `e.helpers.maps`, and `e = f()` writes `e`;
- passing such a place `inout`, to a function, an operation, a method or a function value, or as the `inout` receiver of a method, writes the place followed by each path of the callee's write set for that parameter, its parameter name left out, up to the first step that is not a field or a tuple element; for a callee whose write set is not known, which is a call through a function value, a trait method called through a type parameter, a capability operation, an implementation method and a function with no body that declares no write set, it writes the place itself. So `bump(inout e.counters)` writes `e.counters.hits` when `bump` writes `c.hits`, and `apply(inout e)` through a function value writes `e`.

The paths a body writes are found together for the functions of a cycle of calls, as the smallest sets that satisfy these rules. Assignments to `var` locals write nothing, whatever value they were given, and a lambda's body writes no parameter of its function (@lambdas). Decided by the owner on 2026-12-25.

*Declared and inferred.* A public top-level function that has an `inout` parameter of a record or tuple type MUST declare its write set (`BONE-CONTRACT-011`, at the function's name), and the message gives the inferred one: `public function wasm::global writes e.globals, e.global_ids and declares no writes clause`. Any other function may declare one; a private function without one has its write set inferred. A declared write set MUST cover every path its body writes: a path it does not cover is `BONE-CONTRACT-012`, at the first assignment or call in source order that writes it, as `e.data += bytes writes e.data, which the writes clause of static_text does not allow`; under `writes nothing` every write to an `inout` parameter of a record or tuple type is one (decided by the owner on 2026-12-25). A declared set may cover more than the body writes, as a declared row may contain more effects (@rows), so that a later version may write more without changing its callers' contract. An `inout` parameter of any other type, `inout Int64`, `inout Bytes` or `inout List<Entry>`, may be named whole in a `writes` clause and is otherwise covered by the parameter's mode alone. A write set is written, in messages and in the contract view, in the order of the parameters, and of the fields and elements of each. Decided by the owner on 2026-12-25.

The write set is checked when the program is checked, with no run-time cost: whatever the function does, a part it does not write is the value the caller passed (@value-semantics). Decided by the owner on 2026-12-25.

== Contract purity <purity>

A contract condition, the condition and the error of a `fails` guard, a refinement predicate and the `fails` error of a refined type (@refined), a `match` or `recover` guard, a loop specification and the body of a quantifier (@quantifiers) are _predicates_. A predicate MAY call only functions and capability operations whose rows are empty, MUST NOT call a function or operation that takes an `inout` argument, and MUST NOT declare a `var`, assign, loop, `break`, `continue`, `return`, `fail`, `try`, or stop at a defect with `panic`, `require` or `unreachable` (@defects). Every violation of this rule is `BONE-CONTRACT-002`, wherever the predicate is written and however predicates nest: a guard inside the body of a quantifier inside a contract condition is held to it, and reported, as the condition is. Decided by the owner on 2026-12-15. A refined type's `fails` error is held to every part of the rule as its predicate is, and a call that can fail in it is `BONE-FAIL-008`, as in any predicate. Decided by the owner on 2026-12-19.

*Statements the parser rejects.* In every predicate, a contract clause (`requires`, `ensures`, `fails` and a function's `decreases`), a refinement predicate and its `fails` error, the body of a quantifier, a `match` or `recover` guard, and a loop's `invariant` and `decreases` clauses, eight statements are `BONE-PARSE-022` instead: `return`, `fail`, `panic`, `loop`, `while`, `for`, `break` and `continue`. They are rejected at any depth, in a block, an `if` or a `match` arm there, but not in the body of a lambda, which is a function body of its own (@lambdas). Each is reported once: a `break` or `continue` there is not also `BONE-PARSE-001`, even in the clauses of the loop it would leave. Everything else that breaks the rule there, `unreachable`, `require`, `let … else`, `var`, assignment and every call that is not allowed among them, is `BONE-CONTRACT-002`. Decided by the owner on 2026-12-15. A predicate may use quantifiers, which are pure. A predicate can still stop with a runtime error, for example overflow; that is reported as the runtime error, not as a false condition.

== Conditions that say nothing <vacuity>

A condition that holds on every call says nothing, and one that holds on none makes its function impossible to call or to return from. The compiler rejects the conditions it can be sure are one or the other, by the rules below, with `BONE-CONTRACT-009` at the condition; the message names the rule, as in `requires 1 + 1 == 2 says nothing: it mentions no parameter`. The rules are syntactic: a condition they do not recognize is accepted, and whether a condition that held on every input says more than its types is not decided (@evidence-status). They apply to the `requires` and `ensures` conditions of every function, capability operation, trait method and implementation method. Decided by the owner on 2026-12-25.

- *Constant:* a `requires` condition in which no parameter appears, or an `ensures` condition in which no parameter, `result` or `old` appears, `Self` counting as a parameter of an operation or method, and in an operation the names of its capability's data fields and source too, since they read parts of `Self` (@capabilities). A constant `ensures` condition is reported by this rule, not the next. Decided by the owner on 2026-12-25.
- *About the arguments only:* an `ensures` condition in which neither `result` nor an `inout` parameter appears outside `old(…)`. It is a fact about the arguments, which the body cannot change: it belongs in `requires`. The message says so: `ensures amount > 0 says nothing about what withdraw did: it mentions neither result nor an inout parameter`. Decided by the owner on 2026-12-25.
- *Restates a refinement:* a condition each of whose `&&` operands is `x.value` compared with something the refinement predicate of x's type already states, where x is `result` or a parameter declared with a refined type of the package, the package of the declaration whose condition it is. An operand is stated when it is one of the predicate's `&&` operands with `x.value` for `self`, or when it compares `x.value` with an `Int64` literal (`<`, `<=`, `>`, `>=`, `==`, `!=`) and the literal bounds of the predicate imply it: with `type Count = refined Int64 where self > 0 && self <= 1000`, `result.value >= 0`, `result.value != 0` and `result.value < 5000` all say nothing, `result.value > 1` does. Decided by the owner on 2026-12-25.
- *Decided by its types:* a condition each of whose `&&` operands compares an expression with itself (`x == x`, `x <= x`, `x != x`), or compares `length(e)` or `byte_length(e)` with an `Int64` literal that every length satisfies or none does (`>= 0`, `> -1`, `!= -1`, `< 0`), a length lying between 0 and the largest `Int64`. Decided by the owner on 2026-12-25.

A narrowing or a minting (@wrappers) whose result is a capability with data fields MUST state an `ensures` block, not `ensures nothing`: otherwise nothing checked relates the data it gives out to what it was given (`BONE-CONTRACT-010`, at its name: `narrowing probes::LimitedModule.narrow states nothing about the data it gives out`, or `minting probes::limited …`). An operation is named after its capability, `module::Capability.operation`. Decided by the owner on 2026-12-25.

== Checking

Contracts are always checked at run time, in every run:

+ On entry, the `requires` conditions are evaluated in order. A false one stops the program with a precondition violation at that clause.
+ The guards of a `fails` block are tried in order; the first whose condition holds makes the function fail at once, without the following steps (@failure-contracts).
+ The `old(…)` snapshots are taken.
+ A recursive function's `decreases` measure is evaluated and compared with its caller's (@recursion).
+ On every normal return, the `ensures` conditions are evaluated in order, before `inout` arguments are written back. A false one stops the program with a postcondition violation.
+ When the body fails, `ensures` is skipped and the error is checked against the pattern lines of the `fails` block.
+ A refined type's predicate is evaluated at every construction.
+ The same applies around every capability operation, whether its body is Bone code or the host serves it.

There is no mode in which accepted clauses are skipped. Loop clauses are checked as @loops describes, and recursion measures as @recursion does.

== Contracts on abstractions <abstraction-contracts>

Every declaration with a body takes the clauses a top-level function takes, `requires`, `ensures`, `fails` and `decreases`, and they are checked the same way: a capability operation with a body, and a method of an `implementation`. The one exception is `requires` on an implementation method (below). A method's clauses are checked whichever way it is called, directly or through a generic call such as `item.price()` that reaches it. An operation the host provides has no body: it takes `requires`, `ensures` and `fails`, and no `decreases` (`BONE-PARSE-019`).

*Trait methods.* A trait's method declaration takes `requires`, `ensures` and `fails`. They are the contract of every implementation of that method: a reader of the trait knows what any implementation does without opening one. A declaration has no body, so it takes no `decreases` (`BONE-PARSE-019`); a measure belongs to an implementation.

- *Typing.* A trait's clauses are typed once, against the trait's declaration: its parameters, its result for `result`, and `Self` kept abstract. `Self` is bounded by the trait, so a clause may call the trait's methods on a value of type `Self`, as in `self.count()`; it cannot use what only some implementing types have, such as a field.
- *`Self` as a type argument.* A clause may pass a `Self` value to a generic function. There `Self` is a type argument that satisfies the trait's own bound and no other: in a clause of `Ordered`, `same(self, other)` may call `function same<T: Ordered>(a: T, b: T)` or a function whose parameter has no bound, and a call of a function that needs another bound is `BONE-TYPE-022`, even when every implementing type has the other trait. A type that contains `Self`, such as `List<Self>`, satisfies no bound. When the clause is checked at an implementation, `Self` is the implementation's type, and the call is a call of the function for that type. Since a type argument is data (@generics), a trait with a clause in which `Self` is, or is inside, a type argument, written or inferred, as in such a call, `[self]` or `Option.some(self)`, cannot be implemented for a type that is or holds a capability or a function (`BONE-TYPE-032`, at the implementation). A call of the trait's methods in the generic function may reach any implementation, so a clause that calls a generic function that calls the clause's own method is a cycle through a contract (@recursion). Decided by the owner on 2026-12-21.
- *Checking.* The clauses are checked at whichever implementation a call reaches, directly or through a generic call: on entry the trait's `requires`, then its `fails` guards, then the implementation's guards; on a normal return the trait's `ensures`, then the implementation's; on a failure the error must match a pattern line of the trait or of the implementation, when either has one. The trait's parameters stand for the implementation's by position, whatever the implementation names them, and a call on `Self` in a clause reaches the same implementation's method.
- *Implementations.* An implementation method may add `ensures`, `fails` lines and `decreases`, which a caller that knows the concrete type can rely on. It may not declare `requires` (`BONE-PARSE-019`): a caller that sees only the trait cannot know about an extra requirement, so the trait's `requires` is the whole precondition of every implementation.

#listing([A trait's contract, checked at every implementation; the implementation names its parameter differently and adds a postcondition.], ```bone
module stock

enum Problem {
    empty,
    too_large,
}

trait Stock {
    function count(self: Self) -> Int64 effects { pure }
    ensures { result >= 0 }

    function take(self: Self, amount: Int64) -> Int64 effects { fails<Problem> }
    requires { amount > 0 }
    ensures { result == self.count() - amount }
    fails {
        Problem.empty when self.count() == 0
        too_large
    }
}

record Shelf {
    items: Int64,
}

implementation Stock for Shelf {
    function count(self: Self) -> Int64 effects { pure } {
        return self.items
    }

    function take(self: Self, n: Int64) -> Int64 effects { fails<Problem> }
    ensures { result >= 0 }
    {
        if n > self.items { fail Problem.too_large }
        return self.items - n
    }
}
```)

*Capability interfaces.* An interface's operations take `requires`, `ensures` and `fails` and bind every implementation the same way: they are checked at whichever implementation a call reaches, before its own clauses, and an implementation may add `ensures` and `fails` lines but not `requires` (@interfaces). A call the host serves checks the interface's clauses around the host operation.

== Quantifiers <quantifiers>

Quantifiers let a contract, and ordinary code, speak about every element of a list, a map or a range:

#spec-table(
  (1.3fr, 0.5fr, 2fr),
  ([Form], [Type], [Value]),
  (
    ([`all x in s { condition }`], [`Bool`], [Whether the condition holds for every element; `true` over an empty source.]),
    ([`any x in s { condition }`], [`Bool`], [Whether it holds for at least one; `false` over an empty source.]),
    ([`count x in s { condition }`], [`Int64`], [The number of elements for which it holds; 0 over an empty source.]),
    ([`sum x in s { expression }`], [`Int64`], [The sum of the `Int64` expression over the elements; 0 over an empty source. Overflow is the usual `BONE-RUNTIME-INTEGER-OVERFLOW` defect.]),
  ),
)

- The source `s` is a list, bytes, a map (named `(k, v)`, as in `all (k, v) in m { … }`) or a range `a .. b`, and the header is a pattern under the same rules as in `for` (@for, `BONE-TYPE-037`, `BONE-MATCH-004`). It is evaluated once, and the elements are visited in order. The body of `all`, `any` and `count` has type `Bool`, and that of `sum` type `Int64` (`BONE-TYPE-037`).
- *Short-circuit.* `all` stops at the first element for which the condition is false and `any` at the first for which it is true; the remaining elements are not visited, which is observable through defects: an element that would divide by zero after the deciding one is never reached. `count` and `sum` visit every element.
- *Purity.* The body is one pure expression, a predicate, held to the rule of @purity in ordinary code as in a contract. The statements the parser rejects in a predicate are `BONE-PARSE-022` in it (@purity); every other violation of the rule is its code, `BONE-CONTRACT-002`; a call that can fail is `BONE-FAIL-008`. It may read the enclosing function's variables and parameters.
- Quantifiers are expressions and may appear anywhere an expression may: in ordinary code, in `requires` and `ensures`, in the guards of a `fails` block, and in refinement predicates. Quantifiers nest.
- *`old` and bound names.* In `ensures`, `old(…)` is evaluated once on entry, so it cannot mention a name a quantifier binds (`BONE-CONTRACT-003`): write `old(xs)[i]`, not `old(xs[i])`.

Like every contract, a quantifier in a contract is evaluated at run time on every call; its cost is proportional to the size of its source.

#listing([Quantifiers in a postcondition, a precondition, and ordinary code.], ```bone
module journal

public record Entry {
    account: Text,
    cents: Int64,
}

/// The sum of the entries of one account.
public function balance(entries: List<Entry>, account: Text) -> Int64
effects { pure }
ensures { result == sum e in entries { if e.account == account { e.cents } else { 0 } } }
{
    var total = 0
    for entry in entries {
        if entry.account == account { total += entry.cents }
    }
    return total
}

/// Doubles the amount of every entry.
public function doubled(entries: inout List<Entry>) -> ()
effects { pure }
requires { all e in entries { e.cents > -1_000_000 && e.cents < 1_000_000 } }
ensures {
    length(entries) == length(old(entries))
    all i in 0 .. length(entries) { entries[i].cents == old(entries)[i].cents * 2 }
}
{
    for i in 0 .. length(entries) {
        entries[i].cents *= 2
    }
}

test "quantifiers in code and contracts" {
    var entries = [Entry { account = "cash", cents = 500 }, Entry { account = "bank", cents = -200 }]
    doubled(inout entries)
    let positive = count e in entries { e.cents > 0 }
    let stock = ["apple": 3, "pear": 0]
    positive == 1 && balance(entries, "cash") == 1000 && any (_, n) in stock { n == 0 }
}
```)

#listing([A precondition and a postcondition over a list: `insert` keeps a sorted list sorted.], ```bone
module sorting

function sorted(xs: List<Int64>) -> Bool effects { pure } {
    return all i in 1 .. length(xs) { xs[i - 1] <= xs[i] }
}

function insert(xs: List<Int64>, x: Int64) -> List<Int64>
effects { pure }
requires { sorted(xs) }
ensures {
    sorted(result)
    length(result) == length(xs) + 1
    count y in result { y == x } == count y in xs { y == x } + 1
}
{
    var out: List<Int64> = []
    var placed = false
    for y in xs {
        if !placed && x <= y {
            out += [x]
            placed = true
        }
        out += [y]
    }
    if !placed { out += [x] }
    return out
}

test "insert keeps the list sorted" insert([1, 3, 5], 4) == [1, 3, 4, 5]
```)

== Loops <loops>

A `for` loop always ends and takes no clauses (@for). A `while` or `loop` may carry an `invariant { … }` clause, a list of conditions that hold on entry to the loop and after every iteration, followed by a `decreases { e }` clause, an `Int64` measure that is non-negative and strictly smaller after every iteration. A loop that can repeat MUST have `decreases` unless its function's effect row, declared or inferred (@rows), includes `diverge`. Decided by the owner on 2026-12-15.

Both clauses are checked at run time:

- The invariant's conditions are evaluated in order at the head of the loop: on entry, before a `while` condition is first evaluated, and each time an iteration ends and the loop goes round again. A false one stops the program with `BONE-RUNTIME-INVARIANT-VIOLATION` and the message `loop invariant was not satisfied`, located at that condition. A loop that ends by `break`, `return` or a failure is not checked again on the way out.
- The measure is evaluated each time the body is about to run, after a `while` condition that holds. When the body runs again, the measure must have been non-negative when the body last began, and must be smaller now. Otherwise the program stops with `BONE-RUNTIME-DECREASES-VIOLATION` and the message `decreases measure was negative` or `decreases measure did not get smaller`, located at the measure. A run of the body that ends the loop is not held to the bound: `loop decreases { limit - index } { if index >= limit { break } … }` may begin its last run with a negative measure, because no run follows it.

Together the two rules make a loop that passes its checks terminate: the measures at the start of every run but the last form a strictly decreasing sequence of non-negative integers. A runtime error while evaluating a clause, such as a division by zero, is that runtime error.

#listing([A loop with an invariant and a measure.], ```bone
module sums

function sum_to(limit: Int64) -> Int64 effects { pure }
requires { limit >= 0 }
ensures { result >= 0 }
{
    var index = 0
    var total = 0
    while index < limit
    invariant { index >= 0 && total >= 0 }
    decreases { limit - index } {
        index += 1
        total += index
    }
    return total
}
```)

== Recursion <recursion>

A function is _recursive_ when it lies on a cycle of calls. The compiler finds the cycles in a graph with a node for each function, capability operation, method and lambda and for the predicate of each refined type, and an edge from each to each one its body, its contracts or its loop clauses may call, or, from a predicate, each one the predicate or the error it names with `fails` may call:

- a direct call, and a call of a trait method whose implementation is known;
- a call of a trait method through a type parameter: every implementation of that method;
- a call of a capability operation that has a body, and a call through a capability interface: every operation of that name in the program's capabilities that implement the interface (@interfaces);
- naming a function as a value;
- taking a capability operation that has a body as a value, other than as the callee of a call, as `apply(counter.next, 3)` or `let next = counter.next` does: like naming a function. Taken through an interface, it names every operation with a body that implements the interface's;
- a call through a name known to hold a lambda (below): that lambda;
- a call through an open callback (below): no edge;
- any other call through a function value: every function named as a value, every operation taken as a value and every lambda, whose type matches the type of the value called (below);
- whatever checks a refined type's predicate (@refined): a construction `T(x)`, `try T(x)` included, and a record update of a value of the type (@record-update): an edge to that predicate; and from an entry point, an edge to the predicate of each refined type, not generic, that a value of one of its data parameters' types can hold, since the program checks those arguments before the body runs (@entry).

So a function that passes itself, or anything that calls it, as a value is recursive even when no call names it directly.

*Lambdas.* Each lambda (@lambdas) is a node of its own, with the edges of its own body. A lambda's _function_ is the function, test, capability operation or method whose body or contracts contain it, through any lambdas around it; a lambda in a refined type's predicate has none. A lambda runs only when it is called: through a name known to hold it, through a value of a matching type, or as an open callback. Each has an edge to it, from the call or from where the callback is chosen (below), so creating a lambda adds no other edge. Decided by the owner on 2026-12-15.

*Names known to hold a lambda.* A name is _known to hold a lambda_ when a `let` binds it to a lambda, or when a `let` binds it to a name known to hold a lambda, or a lambda captures it from one: a `let` and a capture copy the value, or move it when it carries authority (@lambdas), so the name holds the same lambda. Decided by the owner on 2026-12-25. Calling such a name runs that lambda, so the call's edge goes to that lambda only. Decided by the owner on 2026-12-15.

*Matching types.* A call through any other function value can run only a function, operation or lambda that was stored in a value of the called value's type, and a value of a function type holds only what is assignable to that type: the same number of parameters, each with the same mode and an equal type, and an equal result type; the row may be smaller. So the edges go only to those whose type matches. The type of a function named as a value, of an operation taken as a value and of a lambda is its parameters with their modes, its result type and its row. A function type _matches_ another when they have the same number of parameters, each parameter has the same mode in both, and the parameter types and the result types match in turn. Two other types match when they are the same type, or have the same constructor (the same declared type, or both tuples of the same length) and arguments that match in turn. A type parameter, the `Self` of a trait and `never` match any type, on either side: a lambda in a generic function may be called through a value whose type has the type argument in place of the parameter, and a function whose result is `never` may be stored where any result is expected. Effect rows are not compared, so no edge depends on which effects, or which capabilities' effects, a row names. Matching keeps every edge a real call can follow, because whatever a value holds was assignable to its type where it was stored. Decided by the owner on 2026-12-15.

*Open callbacks.* A function value whose type's row is the effect-row parameter of the function making the call, or of the function of the lambda making it, is an _open callback_. The row parameter occurs in no result type and in no type argument, so an open callback can only hold a value the caller passed in, or a lambda whose row is that parameter, created by the function or one of its lambdas. So the edge for calling it is placed where the value is chosen, and the call itself has none:

- Passing, for a parameter whose type's row is the callee's effect-row parameter, a lambda or a name known to hold one adds an edge to that lambda. Passing the name of a function, an operation taken as a value, a `let` bound to one of those or a name a lambda captures from such a `let` adds the naming edge, and passing an open callback of one's own passes the choice on. Passing any other value gets the edges of a call through a function value of the type of the value passed.
- Creating a lambda whose row is an effect-row parameter adds an edge to it from the function or lambda that creates it, since an open callback may hold it: `var h: function(Int64) -> Int64 effects { E } = callback` followed by `h = function(x: Int64) -> Int64 { … }` and `h(1)`.

Higher-order functions written with `<effects E>` are therefore not recursive merely because the callbacks given to them call them again. Decided by the owner on 2026-12-14; the edges to lambdas on 2026-12-15.

*Cycles through lambdas.* A lambda has no measure. A cycle of the graph on which every node is a lambda is `BONE-CONTRACT-006`, reported at the function of those lambdas, unless that function declares `diverge`. That holds for a cycle with no function on it, and for one among the lambdas of a larger cycle that also passes through functions: the lambdas of a cycle form no cycle among themselves. Lambdas of a refined type's predicate, which cannot declare `diverge` (@purity), are reported at the type. The functions on a cycle through lambdas need measures, as on any cycle, and such a cycle never recurses only on parts of a parameter (below), since a lambda is called through a value. The lambdas are not reported themselves. Decided by the owner on 2026-12-15.

*Cycles through predicates.* A refined type's predicate has no measure and cannot declare `diverge` (@purity), and it is reached by a construction, not by a call that passes it arguments, so it never recurses only on parts of a parameter (below). A cycle of the graph through a predicate is therefore always `BONE-CONTRACT-006`, reported at each refined type whose predicate is on it, and no other error is reported for that cycle: no measure or effect elsewhere on it can make it acceptable. A predicate that constructs a value of its own type, directly or through the functions it calls, is such a cycle; one that calls ordinary functions, or constructs values of other refined types whose predicates do not lead back to it, is not. Decided by the owner on 2026-12-15.

Every recursive function MUST declare a measure, `decreases { e }`, or the `diverge` effect (`BONE-CONTRACT-006`), with one exception below. The measure follows the `requires`, `ensures` and `fails` clauses and comes before the body. It is a single pure `Int64` expression over the parameters; it cannot name `result` or use `old`. A method of an `implementation` and a capability operation with a body declare one in the same place, and the same rules apply to them (@abstraction-contracts).

*Generic functions.* A function with type parameters or an effect-row parameter MUST NOT call itself by name: neither directly, as `count(values, at + 1)` in the body of `count<T>` does, nor through functions it calls by name, as when `count` calls `helper` and `helper` calls `count` (`BONE-TYPE-019`, at the function's name). Only a call that names a function declaration counts, in a function's body or clauses; a call inside a lambda belongs to the lambda. So a cycle that passes through a call of a trait method or a capability operation, through a lambda or through a function value is allowed, and needs a measure or `diverge` like any other. Decided by the owner on 2026-12-20.

#listing([A measure for recursion.], ```bone
module sums

function sum_to(n: Int64) -> Int64
effects { pure }
requires { n >= 0 }
decreases { n }
{
    if n == 0 { return 0 }
    return n + sum_to(n - 1)
}
```)

The measure is checked at run time, as a loop's is. It is evaluated on entry, after `requires` and the `fails` guards hold. When the function was called from the body of a function on the same cycle that has a measure, or from a lambda on the cycle that passes one on (below), that caller's measure must have been non-negative, and the new measure must be smaller than it. Otherwise the program stops with `BONE-RUNTIME-DECREASES-VIOLATION` and the message `decreases measure was negative` or `decreases measure did not get smaller`, located at the callee's measure. Functions on one cycle compare their measures on one scale, so mutually recursive functions choose measures that agree. A call that recurses no further is not held to the bound: as with a loop, the last call may begin with a negative measure. Calls made while a function's contracts are evaluated, and calls from a function without a measure, are not compared. A function on no cycle, such as `map` called from a measured function, passes the measure of the body that called it on to what it calls, so a call that comes back to the cycle through it is compared like a direct one.

*Lambdas at run time.* A call of a lambda on a cycle is an _activation_ of that cycle, as a call of a function on it is. A lambda has no measure of its own. When it is entered, it passes on the measure of its cycle's most recent activation on the call stack, if that activation is a function running its body with a measure or a lambda that passes one on, and its calls into the cycle are compared with that measure, as calls from a measured body are. So a lambda cannot carry the larger measure of the activation that created it into a later one. A lambda may be entered while the most recent activation of its cycle is a lambda only when the graph has a path from that lambda to it on which every node is a lambda, and, when it lies on a cycle of lambdas alone, only when it is not already running above the cycle's most recent activation of a function on the call stack, or anywhere on it when none is running; otherwise the program stops with `BONE-RUNTIME-DECREASES-VIOLATION` and the message `decreases measure did not get smaller`, located at the lambda entered. A lambda that calls a lambda it contains has an edge to it, so being contained is one such path. A cycle's lambdas form no cycle among themselves unless a function that contains them declares `diverge` (above), so the paths between them never lead back, and between two activations of functions of a cycle each lambda of the cycle runs at most once: the functions' measures bound every run around the cycle. In a function that declares `diverge`, a cycle of lambdas alone stops when one of its lambdas is entered while it is still running, with no function of the cycle in between. Decided by the owner on 2026-12-15.

- *No activation on the stack.* A lambda called when no activation of its cycle is running, such as one that left the call that created it through a result or a record, enters the cycle as a call from outside it does: it passes on no measure, and a function it calls begins a new descent.
- *Called from elsewhere.* Which function calls the lambda does not matter: only the stack decides. A call from the lambda into another cycle is an entry into that cycle, which is not compared.
- *A lambda on no cycle* is measured as a function on no cycle is: like `map`, it passes on the measure of the body that called it.
- *What is compared.* A measure is one `Int64`, so the comparison is between two integers. A measure that is a tuple, or several values compared in order, is `BONE-CONTRACT-001` in this version.

Decided by the owner on 2026-12-15.

*Recursion on parts of a parameter needs no measure.* A cycle needs none when one parameter of each function on it can be chosen so that every call along the cycle passes, for the callee's chosen parameter, a _part_ of the caller's chosen parameter, and the calls that pass a part that is not strict do not by themselves form a cycle. So every cycle of calls passes a strict part at least once.

A value is a part of itself. A _strict part_ of a value is a field or element of it (`tree.left`, `pair.0`, `items[i]`, `wrapped.value`), a name a `match` on it binds inside a variant, record or tuple pattern, an element a `for` over it binds, or a part of any of those; a part of a strict part is strict. Besides, a part of the chosen parameter is:

- a name a `let` or `let … else` binds from a part: a name its pattern binds inside a variant, record or tuple pattern is a strict part, and a name bound to the whole value is the same kind of part as the value;
- the value of a `match`, an `if` or a block, when the value of every branch that completes is a part of the parameter; it is a strict part when every one is. A branch that returns, fails, panics, breaks or continues, or whose type is `Never`, does not complete;
- a call of a _helper_ whose argument for a parameter `p` of the helper is a part: a strict part when that argument is one. A helper is a function with `effects { pure }`, not on the cycle being checked, whose every result is, by these rules, `p` or a part of it, where `p` is not `inout` and is not assigned to. A helper may be recursive itself: while its results are checked, its calls on its own cycle are taken to return a part of what they are passed for `p`, which holds of every call that returns, by induction on the length of its evaluation;
- a variant with exactly one field, built around a strict part: `Expr.block(body)`, `Option.some(rest)`, with `body` and `rest` strict parts. It is a part, never a strict one. A variant built around a part that is not strict is not a part.

A name bound by `var`, and every other value the function builds (a record, a tuple, a list or a map it writes, a distinct value, a variant with no field or with several, or a one-field variant around anything but a strict part), is not a part. The chosen parameter must not be `inout` or assigned to. A call through a function value, a function named as a value or an operation taken as one never satisfies the rule.

Such a cycle ends. Let the _size_ of a value count its constructors: a record, a variant, a tuple, a distinct or refined value, a list or a map is one more than the sizes of its fields, elements, or keys and values, added up; any other value is one. Values are finite (@records), so sizes are natural numbers. A strict part is smaller than the value it is a part of, and a part is no larger. A one-field variant built around a strict part `s` of `v` has size `1 + size(s)`, which is at most `size(v)`: it is no larger than `v`, so it is a part of whatever `v` is a part of. Around a value that is not smaller than `v` it could be larger, which is why only a strict part counts, and why it is not itself strict. So along every chain of calls on the cycle, the size of the chosen argument never grows. The calls that pass a part that is not strict form no cycle, so a chain of more calls than the cycle has functions includes a call that passes a strict part, and the size falls; it cannot fall for ever.

A capability operation's parameters include the capability it is called on, `Self`; a wrapper's source (@wrappers) is a strict part of it. So a wrapper's operation that calls an operation on its source, directly or through an interface, recurses on a part of `Self`: a chain of wrappers that each call through to their source needs no measure, since the chain is finite. One that takes its source's operation as a value, as `apply(below.depth)` does, names it, and needs a measure. Decided by the owner on 2026-12-15: names bound by `let`, values of branches, helpers, calls that pass a part that is not strict, and one-field variants.

```bone
enum Chain { end, link(value: Int64, rest: Chain) }

function sum(chain: Chain) -> Int64 effects { pure } {
    return match chain {
        end => 0
        link(value, rest) => value + sum(rest)
    }
}

function depth(chain: Chain) -> Int64 effects { pure } {
    let link(_, rest) = chain else { return 0 }
    return 1 + measured(rest)
}

function measured(chain: Chain) -> Int64 effects { pure } {
    return depth(chain)
}
```

`depth` passes a strict part, `rest`, bound by `let … else`; `measured` passes its parameter unchanged. In a syntax tree, a helper and a one-field variant let a statement be checked as an expression:

```bone
function field_value(field: FieldValue) -> Expr effects { pure } {
    return match field.value {
        some(value) => value
        none => Expr.name(field.name)
    }
}

function statement_size(statement: Statement) -> Int64 effects { pure } {
    return match statement {
        show(value) => expression_size(value)
        repeat(times, body) => times * expression_size(Expr.block(body))
    }
}
```

`field_value` is a helper: `value` is a strict part of `field`, and `Expr.name(field.name)` is a one-field variant around one, so each result is a part of `field`. A call `field_value(f)` with `f` an element of a list the caller was passed is a strict part. `Expr.block(body)` is a part of `statement`, since `body` is a strict part of it, and `expression_size` passes `statement_size` a strict part again, so every cycle through the two passes a strict part.

*The compiler's limit.* Choosing a parameter of each function on a cycle is a search whose length can grow exponentially with the cycle. The compiler stops it after 100,000 steps and reports each function on the cycle that would otherwise need a measure with `BONE-CONTRACT-007`. That is not a verdict on the program, which may recurse only on parts of a parameter: it says the compiler's limit was reached. A measure or `diverge` on each function of the cycle avoids the search. Decided by the owner on 2026-12-15.

*A cycle through a contract.* A measure does not bound a call that a contract makes, since measures are compared only for calls from bodies. A function's own `decreases` measure counts as one of its contracts here: the calls made while it is evaluated are not compared either. Decided by the owner on 2026-12-15. So when a contract calls back into a cycle its function is on, the cycle must recurse only on parts of a parameter (`BONE-CONTRACT-006`). A contract cannot call a function that may `diverge`.

Together with the rules for loops and `for` (@for), a function without `diverge` therefore ends, or stops with a runtime error, on every input.

== Tests <tests>

`test "label" expression` declares a test; the expression, often a block, has type `Bool`. Tests are private and have their effects inferred. A test takes no parameter or one, `test "label" (root: capability Authority) expression`, which `bone test` supplies with a new `Authority` for each test (@capabilities). A parameter of another capability type is `BONE-TYPE-044`; a mode, a second parameter or a data type is `BONE-PARSE-001`. Decided by the owner on 2026-12-23. A test takes no modifier and no annotation: `public`, `private` or an annotation before `test` is `BONE-PARSE-021`. Decided by the owner on 2026-12-20. `bone test` runs every test in a package: `true` passes; `false`, a runtime error, a violated contract or an unhandled failure fails. When a test is false, `bone test` says which part: it reports the first false conjunct (@patterns) of the test's final expression --- the expression itself, or a block's last expression, taken again when that is a block --- with its location and its source, the span of the conjunct (@diagnostics). When that conjunct is a comparison (`==`, `!=`, `<`, `<=`, `>`, `>=`), the report also gives the values of both operands, written as in diagnostics (@entry). The module of tests finds that conjunct as it runs the test, and leaves the report for the host (@wasm). The report never changes a result. A test has no row to declare errors in, so it may `fail` with, and let propagate, any error type. Tests receive no other capability: a test that needs one of the host's uses an implementation of its interface written in Bone (@interfaces).

```text
FAIL "formats" (examples/json/tests.bone): 157:9 is false: format(value) == expected
  left:  "[\n  1\n]\n"
  right: "[1]\n"
```

Test reports decided by the owner on 2026-12-15.

== Evidence status <evidence-status>

Every clause the compiler accepts is checked as the program runs; no clause is only declared. "Checked" means, for each kind of clause:

- `requires`: on every call, before the body runs.
- `ensures`: on every normal return, with `result` and `old` bound.
- `fails`: each guard `error when condition` on entry, after `requires`; each error pattern when the function fails.
- A refinement predicate: whenever a value of the refined type is constructed or converted to it.
- `invariant` and `decreases` on a loop: as @loops describes; `decreases` on a function: as @recursion describes.

A violation stops the run with the code for its kind of clause (@runtime-errors).

`bone contracts --evidence` (@bone-contracts) also shows what running a function showed about its contract. Above each function that states a `requires`, `ensures` or `fails` clause, `ensures nothing` among them, it prints one line, after the line `--targets` writes. The line starts `runtime-checked` and says what happened when the function was run, with every contract checked, on the calls the package's tests make to it and on inputs generated from its parameter types that its `requires` admits (@diff-inputs). Methods of implementations are not run yet and get no line:

```text
// evidence: runtime-checked; held on 1 test call and 200 generated inputs
// evidence: runtime-checked; broken on 1 input, tried on 108 generated inputs; no test calls it; with value = 0: stopped: ensures contract was not satisfied
// evidence: runtime-checked; stopped on a defect on 2 inputs, tried on 200 generated inputs; no test calls it; with point = Point { x = -2, y = 0 }, dx = -9223372036854775807: stopped: checked Int64 arithmetic overflow
```

_held_ means that no input tried broke a contract or stopped the function; when the function states no `ensures` condition, the line says so, `(it ensures nothing)` or `(it states no ensures)`, because then it says only that the function did not stop. Decided by the owner on 2026-12-25. When the function failed on some of them, with errors its contract allows, the line says how many it returned on, as in `held on 200 generated inputs, 69 of which returned`: a function that failed on every input showed nothing about its `ensures`. Decided by the owner on 2026-12-20. _broken_ means some input broke a contract the function is held to: its own `ensures` or `fails`, a refinement, the `requires` of something it calls, or a loop clause. When the contract is that of another function, the line names it, as in `stopped: requires contract was not satisfied (in pay_for)`. _stopped on a defect_ means that no input broke a contract and some input stopped the function on a fault no contract describes, such as an overflow. Either line shows one such input, the shortest found, and what happened. The input is written as in diagnostics, `name = value` for each parameter. It is shown after `with (from a test)` when a test makes that call, so that a reader knows the package itself produces it; any other is an input the signature admits. An input longer than 240 bytes is cut and ends in `...`. Decided by the owner on 2026-12-20.

A function that takes no arguments is run once: `held when run (it takes no arguments)`. _not run_ gives the reason in parentheses: the function takes a capability, a function, or a type parameter with a trait bound; no value of a parameter's type could be generated, `no value of Load could be generated`, which names the first such type; no generated input satisfied its `requires`; or it did not finish on any input. _no test calls it_ marks a function whose evidence comes from generated inputs alone. It is not said of a function with type parameters, whose test calls are not kept (@diff-inputs), nor of one that tests call only with inputs its `requires` refuses.

An input on which the function does not finish within the limits of a call (@diff-inputs) is no evidence for or against its contract, and is not among the inputs counted. The line gives the number of them: `held on 99 generated inputs; did not finish on 19 more inputs`. When the inputs of a function reach their common step limit, `(stopped at its step limit)` follows the count. When a test does not finish while its calls are recorded, a line on standard error says so: `bone: recording the calls of 2 tests did not finish; calls they would have made are not among the inputs`. Recording takes steps too, so such a test may well pass in `bone test`; the line's wording was decided by the owner on 2026-12-21. Decided by the owner on 2026-12-20.

Inputs are generated as @diff-inputs says: boundary values first, among them those at the bounds a refinement states, then random ones, and the input shown is shrunk to a smallest one that fails in the same way. `--seed N` draws other inputs; for an N other than 0 the output then starts with the line `// evidence: generated inputs from seed N` and a blank line, before any boundary lines (@bone-contracts). Decided by the owner on 2026-12-21. Like `bone diff`, this is evidence, not proof: a contract broken only on inputs that neither the tests nor the generator reach is not found. Proof is not planned. When the functions cannot be run at all, the command prints the reason and no view, and exits with status 1.

== Status of contract features

#status-table((
  ([`requires`, `ensures`, `result`, `old`, purity rules], [Implemented]),
  ([Runtime checking, always on], [Implemented]),
  ([Contracts on capability operations], [Implemented]),
  ([Contracts, including `decreases`, on implementation methods and capability operations with a body], [Implemented]),
  ([Contracts on trait method declarations, binding every implementation], [Implemented]),
  ([Contracts on capability-interface operations, binding every implementation], [Implemented]),
  ([`invariant`, `decreases`, checked at run time], [Implemented]),
  ([Measures for recursion, checked at run time], [Implemented]),
  ([Recursion without a measure on parts of a parameter, through `let`, branches, helpers, calls that pass a parameter on, and one-field variants], [Implemented]),
  ([`test` declarations, `bone test`], [Implemented]),
  ([`bone test` names the first false conjunct of a false test, with the operands of a comparison], [Implemented]),
  ([Quantifiers `all`, `any`, `count`, `sum` in contracts and code], [Implemented]),
  ([Evidence per function (`bone contracts --evidence`), contract-driven testing on generated inputs], [Implemented]),
  ([Functions that ensure nothing named by `bone contracts --stats`], [Implemented]),
  ([Conditions that say nothing are errors (`BONE-CONTRACT-009`, `-010`)], [Implemented]),
  ([`ensures nothing`; empty `requires` and `ensures` blocks rejected (`BONE-PARSE-017`); shown, counted and compared by `bone contracts` and `bone diff`, run by `--evidence`], [Implemented]),
  ([Public functions state `ensures` (`BONE-CONTRACT-008`)], [Agreed, not yet implemented]),
  ([`writes` clauses and `writes nothing`: parsed, shown, compared, paths checked (`BONE-CONTRACT-013`)], [Implemented]),
  ([Write sets inferred, shown in the view and compared by `bone diff`; declared sets checked (`BONE-CONTRACT-012`)], [Implemented]),
  ([Public functions with an `inout` record or tuple parameter declare `writes` (`BONE-CONTRACT-011`)], [Agreed, not yet implemented]),
  ([Boundary values from refinements, shrinking of failing inputs, `--seed`], [Implemented]),
))

= Modules, packages and identity

== Modules and imports <imports>

Every file names its module with `module a.b.c`. A module may span several files of a package; its private declarations are visible in all of them. `use a.b.Name` makes one public declaration of another module visible in the importing file. Imports between modules may be cyclic. There are no wildcard imports, aliases, relative paths or re-exports.

A grouped import names several public declarations of one module: `use bank.account.{Account, State, withdraw}` means exactly what one `use` line per name means, with the same diagnostics. The group names at least one declaration (`BONE-PARSE-001`); a name that is imported twice (`BONE-RESOLVE-011`), does not exist (`BONE-RESOLVE-009`) or is private (`BONE-RESOLVE-010`) is reported at that name, and an unknown module once, at its path. A group may span lines and may end with a comma. `bone fmt` sorts the names of a group in byte order, so `UpperCamelCase` names come before `snake_case` ones; each name takes the place of the one it replaces, so the author's line breaks stay, and a multi-line group ends with a comma like any multi-line list (@canonical). A group with a comment in it is left in the author's order. The formatter neither merges `use` lines into a group nor splits a group into lines: both forms are canonical. (Agreed with the owner on December 14, 2026.)

== Visibility

A declaration is `private` (the default), visible in its own module, or `public`, importable from any module of the package and of the packages that depend on it (@packages).

== Packages <packages>

A directory is a package: every `.bone` file under it, recursively, is compiled together, except a subdirectory that has a manifest of its own, which is another package. A single file is also a package, with no manifest.

*Manifest.* A file `bone.package` at the root of a package's directory declares the packages it depends on, one per line:

```
dependency ledger = "../ledger"
dependency money = "vendor/money"
```

The name is an identifier; the path, in double quotes, is the dependency's directory relative to the manifest (an absolute path is allowed). Blank lines and the `confine` and `deny` lines of boundaries (@boundaries) are allowed; nothing else is, not even a comment. The manifest is not Bone source, but it MUST be well-formed UTF-8, as a source file must: a line that holds a byte that is not part of a well-formed sequence is a malformed line, whose message names the first such byte and its column. Decided by the owner on 2026-12-21. A package with no manifest has no dependencies, which is how single files and plain directories work. A manifest that cannot be read, a malformed line, a name declared twice, a path that is not a directory or holds no `.bone` file, and a cycle of dependencies stop the load with a message naming the manifest and line, like any other package that cannot be loaded (a `bone.cli-error` of kind `load` in JSON).

*Naming.* A module of a dependency is reached with the dependency's name as the first segment of a `use` path: `use ledger.book.Account`, or grouped, `use ledger.book.{Account, Entry}`. As within a package, only `public` declarations can be imported (`BONE-RESOLVE-010`). Each package's module paths are its own, so a dependency may have a module of the same name as one of the root's. A path whose first segment names no dependency is a path within the importing package; when it names no module there either, it is `BONE-RESOLVE-008`. A module path that begins with the name of one of its package's dependencies would make such imports ambiguous and is `BONE-RESOLVE-015`.

*Transitive dependencies.* A package names only its direct dependencies: if `app` depends on `ledger` and `ledger` on `money`, all three are compiled into the program, but `app` cannot write `use money.coin.Money` until its own manifest names `money`. Dependencies may not form a cycle.

*One package, reached twice.* A package is the directory its path resolves to, after symbolic links, as the operating system resolves it: a `..` after a symbolic link names the parent of the link's target, not the directory the link is in, a dependency's path is resolved from the directory its manifest is in, and the path a command is given may itself be a symbolic link. Diagnostics still name the files by the paths as written. Decided by the owner on 2026-12-20. When it is reached by several paths --- `app` and `ledger` both depend on `money`, perhaps under different names --- it is loaded and compiled once, so its types are the same type everywhere and its declarations have one identity.

*What belongs to the root.* The package a command is given is the root; the others are compiled in. Only the root's `@entry` is the program's entry point: a dependency's entry point is checked but is an ordinary public function. `bone test` runs only the root's tests, `bone fmt` formats only the root's files, `bone contracts`, `bone show`, `bone diff` and `bone patch` show and change only the root's declarations, and `bone inspect` lists every compiled file. `bone merge` merges the root's source files only: the manifest is not merged, the merged package is checked with the dependencies `ours` names, and a merge written to a new directory does not copy the manifest. A module built by `bone build` carries no source and reads none when it is run, the root's or a dependency's; failures in a dependency are located in the dependency's files. (Agreed with the owner on December 14, 2026.)

== Boundaries <boundaries>

A manifest may also say which parts of the source may hold a capability: a _boundary_. A reviewer then reads the manifest and the signatures, not the bodies, to know where a capability can be reached, and source edits cannot widen a boundary, since only the manifest draws it. The checker enforces boundaries, and `bone diff` and `bone merge` report changes to them (@tooling). Decided by the owner on 2026-12-19.

```
dependency payments = "../payments"
confine Directory to app
confine billing.refunds::Refunds, payments.api::Payments to app, billing.refunds, web.refunds
deny Directory, ReadDirectory in ui.*
deny Directory in "src/ui"
```

*Lines.* Beside `dependency`, a manifest has two kinds of line, in any order:

```text
line         := dependency | confine | deny
confine      := "confine" capabilities "to" places
deny         := "deny" capabilities "in" places
capabilities := capability ("," capability)*
capability   := NAME                    a capability of the prelude
              | path "::" NAME          a capability declared in that module
places       := place ("," place)*
place        := path                    exactly that module
              | path ".*"               that module and every module below it
              | TEXT                    every file of the package under that directory
```

`NAME` is an identifier and `path` a dotted module path, as in `use`: its first segment may be the name of a dependency the manifest declares, and then the rest of the path is a module path of that dependency (@packages), so `ledger.book::Entry` is the capability `Entry` of the module `book` of the dependency `ledger`, and `ledger.*` is every module of `ledger`. A bare `NAME` is one of the prelude's capabilities (@host). A directory, in double quotes, is relative to the manifest's directory and written as names separated by `/`; it is not absolute, and no name is empty, `.` or `..`, so it lies inside the package. Spaces and tabs may surround every token. A line that does not have this form, such as `confine` with no `to`, an empty list of capabilities or places, or a directory with `..`, is a malformed line: it stops the load, as a malformed `dependency` line does.

*Meaning.* A line constrains which declarations may hold the capabilities it names (below):

- `confine C to P`: a declaration may hold `C` only if it lies in one of the places `P`. Several `confine` lines of one manifest for the same `C` allow the union of their places.
- `deny C in P`: no declaration that lies in one of the places `P` may hold `C`. A `deny` wins over a `confine`.
- A capability that no line names may be held anywhere.
- The module that declares `C` may always hold it; it needs no `confine` line. A `deny` that covers that module, or any of its files, is `BONE-BOUNDARY-005`.

A declaration _lies in_ a module place when its module is that module, or, for `path.*`, that module or one whose path begins with the path and a dot. It lies in a directory place when its file belongs to the manifest's own package and is under that directory. A module whose files are in two directories is matched file by file.

*Scope.* A manifest's lines govern the declarations of its own package and of every package it depends on, directly or not. Its places name only modules of its own package and of its direct dependencies, so a place never covers a declaration the manifest cannot name, and such a declaration may not hold a capability the manifest confines: `confine Console to app` in the root's manifest keeps `Console` from every dependency. A dependency's lines never govern the packages that depend on it. Where several manifests govern a declaration, every one of them must allow what it holds. The prelude is governed by no manifest, and a single file has no manifest, so no boundaries.

*What holding is.* The declarations that hold are the top-level functions, including the entry point; capabilities, together with their operations; implementations, together with their methods; and tests. A lambda is part of the declaration it is written in, so what it captures is held there. A declaration that receives it, as a callback or as the result of a call, holds a function value, which holds nothing; the call that creates it holds the arguments it is given (@callbacks, @wrappers). A declaration _holds_ `C` when `C` occurs in the type of any of these:

- a parameter, in any mode (by value, `borrow`, `inout`), including the entry point's capabilities the host supplies;
- its result;
- a local, however bound: by `let` or `var`, by a pattern of `let`, `for`, `match`, `recover` or `is`, including the parts of a pattern written `_`;
- an expression in its body, its contracts or its clauses: the result of a call, a field read, a capability literal, an argument passed onward (`f(g())` holds what `g` returns), the receiver of an operation call;
- for a capability, its source: `capability W from s: capability C { … }` holds `C` at its `from` clause.
- for a capability, `Self` in its operations (@capabilities) where an expression uses it: reading a field of it, calling its operation, passing it or updating it with `with` holds the capability. `Self` is in scope in every operation with a body but is not a parameter, so an operation that does not use it does not hold the capability for it. Decided by the owner on 2026-12-24.

`C` _occurs in_ a type when the type is `capability C`, a bound operation of a `C`, or a record, enum or tuple type with a field or payload in which `C` occurs. Type arguments are data (@generics), so a generic type hides nothing, and a function type holds nothing, since its callers supply what it takes. Records, enums, distinct and refined types, traits and interfaces hold nothing themselves: the declarations that handle their values do.

*Wrappers count by their own type.* Holding a `ReadOnlyFiles` (@wrappers) is not holding the `Files` inside it. The wrapper's own declaration holds `Files`, by its `from` clause and in its operations, and so does a function of its module that builds it from a `Files`, the only place one can be built (@capabilities). So the boundary on `Files` decides where wrappers of it may be declared and built, and the boundary on the wrapper decides where it may go. This is what makes a wrapper useful across a boundary.

*Interfaces count by the type held.* A capability `C` that implements an interface `I` may stand where a `capability I` is expected (@interfaces). An expression of type `capability C` that stands where a `capability I` is expected is `BONE-BOUNDARY-002` unless every place of the program that may hold `I` may hold `C`: every module, file by file, of every package of the program but the prelude. A capability that no line names passes always. A boundary on an interface does not cover its implementations: each type is judged on its own, and this rule keeps an implementation from leaving its boundary as the interface.

*When.* Boundaries are checked when the types check, before effects. The manifests' own errors, `BONE-BOUNDARY-003` to `-005`, come first, the root's manifest first and then the dependencies' in package order, each in line order. When there are any, nothing else about boundaries is reported. Errors in `bone.package` files come before every diagnostic in a source file. Then `BONE-BOUNDARY-001` and `-002` follow, in source order (@diagnostics). A declaration that breaks one line for one capability is reported once, at the first place in source order where it holds the capability; the message names the declaration and the line: `function web.files::serve holds capability Directory, which bone.package:3 confines to app`, or `…, which bone.package:4 denies in ui.*`, the declaration named by its kind and `module::name` as `bone diff` names it (@bone-diff) and the capability and places as the line writes them. For `BONE-BOUNDARY-002` the message names the first place, in package order, that may hold the interface and not the capability: `capability store::Disk given as capability store::Store, which ui.panel may hold, where bone.package:3 confines store::Disk to app`. A manifest is named by its path relative to the root package's directory. The manifest line is a second location of the diagnostic, in the file `bone.package`; with `--diagnostic-format=json` it is an ordinary location of that file with the role `secondary`. A boundary changes nothing at run time.

#spec-table(
  (1.25fr, 2.6fr),
  ([Code], [When, and where it is located]),
  (
    ([`BONE-BOUNDARY-001`], [A declaration holds a capability that a manifest line does not allow where it lies. At the first place in source order where the declaration holds it, with the manifest line as second location.]),
    ([`BONE-BOUNDARY-002`], [An expression of a capability type stands where an interface is expected, and the interface may be held in a place where the capability may not. At the expression, with the manifest line that does not allow the capability there as second location.]),
    ([`BONE-BOUNDARY-003`], [A manifest line names no capability: a path that names no module, a module that declares no such name, a declaration that is not a capability, or a bare name that is not one of the prelude's capabilities. At the name in the manifest.]),
    ([`BONE-BOUNDARY-004`], [A module place matches no module of the packages the manifest names, or a directory place holds no source file of the manifest's package. At the place in the manifest.]),
    ([`BONE-BOUNDARY-005`], [A `deny` line covers the module that declares a capability it names. At the manifest line.]),
  ),
)

#status-table((
  ([`confine` and `deny` lines in `bone.package`; `BONE-BOUNDARY-001` to `-005`], [Implemented]),
))

== Declaration identity <identity>

Every top-level declaration has a semantic identity, printed as `sem:1:` followed by 32 hexadecimal digits. By default it is derived from the module path, the declaration kind and the name, so moving a declaration to another file or reordering a file does not change it. A public named declaration may instead carry `@stable("token")`; its identity is then derived from the token, so it survives renaming and moving to another module. Tokens are unique within a package. A declaration whose name, or a test whose label, repeats an earlier one of its module in package order is `BONE-RESOLVE-001`, at the later one, which is otherwise not checked: it has no identity and is not an entry point. `BONE-IDENTITY-003` reports two `@stable` tokens that are equal within a package. Decided by the owner on 2026-12-20.

#listing([A stable identity.], ```bone
module billing

@stable("billing.discount.v1")
public function discount(amount: Int64) -> Int64
effects { pure }
requires { amount >= 0 }
{
    return amount / 10
}
```)

*Identities across packages.* A dependency's identities are derived as above with one more input: the dependency's directory relative to the root package's, such as `ledger` or `../money`. So a dependency's module `coin` and the root's own module `coin` declare distinct identities, and `@stable` tokens are unique within a package, not across packages; the root package's identities depend only on its own source, wherever it is. A dependency's identities are stable as long as it stays at the same place relative to the root.

Identities are what the contract tools match declarations by (Chapter 11). Private declarations cannot carry `@stable`, so renaming one is a removal plus an addition. Fields, variants, trait and capability members, and locals have no identity of their own and are matched by name.

== The prelude and the standard library <prelude>

There is one prelude, a Bone source file (module `bone.prelude`, `prelude/prelude.bone` in the compiler) compiled with every package. Its public declarations are visible in every module without `use`, after the module's own declarations and its imports, so a module that declares its own `Option`, `List` or `length` uses that one. `Int64`, `Bool` and `Text` are not in the prelude: they name the primitive types in every module, and a record, enum, distinct or refined type, capability or trait declared with one of these names is `BONE-RESOLVE-001`. Decided by the owner on 2026-12-20. The module name `bone.prelude` is reserved (`BONE-RESOLVE-013`). The prelude declares `Option` (@option), the host capabilities `Console`, `ErrorConsole` and `Configuration` (@host), the directory capabilities `ReadDirectory` and `Directory` with the types of their operations `FileError`, `EntryKind` and `Entry` and `valid_path` (@host-files), the program's `Authority` (@capabilities), the integer functions (@expressions), the text functions (@text), `List` (@lists) and `Map` (@maps), the list functions `map`, `filter`, `fold` and `sort_by`, which take a function value such as a lambda (@lambdas), and `slice` on lists. `sort_by` is stable, and since it is fixed Bone code, a comparator that is not a consistent order gives the same permutation in every run.

*Intrinsics.* What cannot be written in Bone is declared in the prelude as an ordinary declaration marked `@intrinsic("name")`, which the compiler implements once, in WebAssembly. An intrinsic type, such as `List<T>`, is declared without a body; an intrinsic function has a signature, an effect row and contracts but no body. Its contracts are checked like any other function's, and a call to it counts toward the call depth. `@intrinsic` applies only to a function or a type (`BONE-PARSE-028`) and only in the prelude (`BONE-RESOLVE-014`). Everything else in the prelude is ordinary Bone: `get` on a list and `keys` are written in Bone on top of the intrinsics. The operators and syntax of the data layer --- `+`, `+=` and ordering on texts and bytes, `+` on lists, literals, indexing, `for` and quantifiers --- are compiled directly, not as calls.

*One name, several declarations.* Only the prelude may declare a name more than once: `length` for `Text`, `Bytes`, `List<T>` and `Map<K, V>`; `get` for `Bytes`, `List<T>` and `Map<K, V>`; `slice` for `Text`, `Bytes` and `List<T>`; `find` and `find_from` for `Text` and `Bytes`; and `to_text` for `Int64` and `Bytes`. Each declaration has its own `@stable` identity. A call chooses the declaration by the type of its first argument; a first argument of any other type is `BONE-TYPE-034`. A declaration of the same name in a module, function or local variable, shadows all of them. A prelude function that is intrinsic or declared several times is not a value: it can only be called (`BONE-TYPE-034`). A generic one, like `keys`, is not a value either, like any generic function (`BONE-TYPE-020`).

`bone contracts` does not list the prelude: it is the same for every program, and this section documents it. The prelude, in full:

#listing([`prelude/prelude.bone`, the standard prelude. It is compiled with every package; as a user package it would be rejected, since `bone.prelude` and `@intrinsic` are reserved.], ```bone
module bone.prelude

public enum Option<T> {
    none,
    some(value: T),
}

/// Standard output, supplied by the host to an entry point that takes it.
public capability Console {
    /// Writes value to standard output, with no added newline.
    function write(value: Text) -> () effects { console.write<Self> }
}

/// Standard error, supplied by the host to an entry point that takes it.
public capability ErrorConsole {
    /// Writes value to standard error, with no added newline.
    function write(value: Text) -> () effects { error_console.write<Self> }
}

/// The host's configuration values, given with `--config=KEY=VALUE`.
public capability Configuration {
    /// The value given for key, or none.
    function read(key: Text) -> Option<Text> effects { configuration.read<Self> }
}

/// Why a file operation failed. path is the path the operation was given.
public enum FileError {
    not_found(path: Text),
    already_exists(path: Text),
    not_a_file(path: Text),
    not_a_directory(path: Text),
    symbolic_link(path: Text),
    denied(path: Text),
    too_large(path: Text),
    other(path: Text, reason: Text),
}

/// What a name in a directory is.
public enum EntryKind { file, directory, link, other }

/// One name in a directory and what it is.
public record Entry {
    name: Text,
    kind: EntryKind,
}

/// A directory the host grants for reading, given with `--dir=NAME=PATH`.
public capability ReadDirectory {
    /// The contents of the regular file at path, unchanged and not validated.
    function read_text(path: Text) -> Text
    effects { filesystem.read<Self>, fails<FileError> }
    requires { valid_path(path) }

    /// The contents of the regular file at path.
    function read_bytes(path: Text) -> Bytes
    effects { filesystem.read<Self>, fails<FileError> }
    requires { valid_path(path) }

    /// The entries of the directory at path, ordered by name, bytewise.
    function entries(path: Text) -> List<Entry>
    effects { filesystem.read<Self>, fails<FileError> }
    requires { valid_path(path) }

    /// What path names, without following a final symbolic link, or none.
    function kind(path: Text) -> Option<EntryKind>
    effects { filesystem.read<Self>, fails<FileError> }
    requires { valid_path(path) }

    /// Whether path names anything.
    function exists(path: Text) -> Bool
    effects { filesystem.read<Self>, fails<FileError> }
    requires { valid_path(path) }

    /// The directory at path, with the same access.
    function subdirectory(path: Text) -> capability ReadDirectory
    authority { result derives_from Self }
    effects { filesystem.read<Self>, fails<FileError> }
    requires { valid_path(path) }
}

/// A directory the host grants for reading and writing.
public capability Directory {
    /// The contents of the regular file at path, unchanged and not validated.
    function read_text(path: Text) -> Text
    effects { filesystem.read<Self>, fails<FileError> }
    requires { valid_path(path) }

    /// The contents of the regular file at path.
    function read_bytes(path: Text) -> Bytes
    effects { filesystem.read<Self>, fails<FileError> }
    requires { valid_path(path) }

    /// The entries of the directory at path, ordered by name, bytewise.
    function entries(path: Text) -> List<Entry>
    effects { filesystem.read<Self>, fails<FileError> }
    requires { valid_path(path) }

    /// What path names, without following a final symbolic link, or none.
    function kind(path: Text) -> Option<EntryKind>
    effects { filesystem.read<Self>, fails<FileError> }
    requires { valid_path(path) }

    /// Whether path names anything.
    function exists(path: Text) -> Bool
    effects { filesystem.read<Self>, fails<FileError> }
    requires { valid_path(path) }

    /// The directory at path, with the same access.
    function subdirectory(path: Text) -> capability Directory
    authority { result derives_from Self }
    effects { filesystem.read<Self>, fails<FileError> }
    requires { valid_path(path) }

    /// The same directory, for reading only.
    function read_only() -> capability ReadDirectory
    authority { result derives_from Self }
    effects { pure }

    /// Creates the file at path or replaces its contents.
    function write_text(path: Text, contents: Text) -> ()
    effects { filesystem.write<Self>, fails<FileError> }
    requires { valid_path(path) && path != "" }

    /// Creates the file at path or replaces its contents.
    function write_bytes(path: Text, contents: Bytes) -> ()
    effects { filesystem.write<Self>, fails<FileError> }
    requires { valid_path(path) && path != "" }

    /// Creates one directory; its parent must exist.
    function create_directory(path: Text) -> ()
    effects { filesystem.write<Self>, fails<FileError> }
    requires { valid_path(path) && path != "" }
}

/// The program's own authority, for capabilities with no host counterpart.
public capability Authority {
    /// Another Authority with the same authority, so one can be given away.
    function share() -> capability Authority
    authority { result derives_from Self }
    effects { pure }
}

/// The number of characters in text.
@stable("bone.prelude.length.text")
@intrinsic("text.length")
public function length(text: Text) -> Int64
effects { pure }
ensures { result >= 0 }

/// value in decimal, with a leading `-` when it is negative.
@stable("bone.prelude.to_text.int")
@intrinsic("int.to_text")
public function to_text(value: Int64) -> Text
effects { pure }

/// The integer text spells: an optional `-` and decimal digits, nothing else.
/// none for any other text and for a value outside Int64.
@intrinsic("text.to_int")
public function to_int(text: Text) -> Option<Int64>
effects { pure }

/// The number of bytes in the UTF-8 encoding of text. Positions in a text
/// are byte offsets from 0.
@intrinsic("text.byte_length")
public function byte_length(text: Text) -> Int64
effects { pure }
ensures { result >= 0 }

/// Whether offset is a boundary of text: 0, byte_length(text), or the offset
/// of a byte that does not continue a character (is not 10xxxxxx).
@intrinsic("text.is_boundary")
public function is_boundary(text: Text, offset: Int64) -> Bool
effects { pure }

/// The bytes of text from start up to, not including, end.
@stable("bone.prelude.slice.text")
@intrinsic("text.slice")
public function slice(text: Text, start: Int64, end: Int64) -> Text
effects { pure }
requires { start <= end && is_boundary(text, start) && is_boundary(text, end) }
ensures { byte_length(result) == end - start }

/// Whether the bytes of needle occur in text at offset.
@intrinsic("text.matches_at")
public function matches_at(text: Text, offset: Int64, needle: Text) -> Bool
effects { pure }
requires { offset >= 0 && offset <= byte_length(text) }

/// The least boundary at or after start where needle occurs and ends on a
/// boundary, or none.
@stable("bone.prelude.find_from.text")
@intrinsic("text.find_from")
public function find_from(text: Text, needle: Text, start: Int64) -> Option<Int64>
effects { pure }
requires { is_boundary(text, start) }

/// The first boundary where needle occurs in text, or none.
@stable("bone.prelude.find.text")
public function find(text: Text, needle: Text) -> Option<Int64>
effects { pure }
{
    return find_from(text, needle, 0)
}

/// Whether other occurs in text.
public function contains(text: Text, other: Text) -> Bool
effects { pure }
{
    return find(text, other) is some(_)
}

/// Whether text begins with the bytes of other.
public function starts_with(text: Text, other: Text) -> Bool
effects { pure }
{
    return matches_at(text, 0, other)
}

/// Whether text ends with the bytes of other.
public function ends_with(text: Text, other: Text) -> Bool
effects { pure }
{
    let start = byte_length(text) - byte_length(other)
    return start >= 0 && matches_at(text, start, other)
}

/// The pieces of text between the non-overlapping occurrences of separator,
/// found from left to right: split("a,,b", ",") is ["a", "", "b"].
public function split(text: Text, separator: Text) -> List<Text>
effects { pure }
requires { byte_length(separator) > 0 }
{
    var pieces: List<Text> = []
    var start = 0
    loop decreases { byte_length(text) - start } {
        match find_from(text, separator, start) {
            some(found) => {
                pieces += [slice(text, start, found)]
                start = found + byte_length(separator)
            }
            none => {
                pieces += [slice(text, start, byte_length(text))]
                return pieces
            }
        }
    }
}

/// The parts with separator between each two.
public function join(parts: List<Text>, separator: Text) -> Text
effects { pure }
{
    var joined = ""
    var first = true
    for part in parts {
        if !first { joined += separator }
        joined += part
        first = false
    }
    return joined
}

/// text without the spaces, tabs, line feeds and carriage returns at either
/// end.
public function trim(text: Text) -> Text
effects { pure }
{
    var start = 0
    var end = byte_length(text)
    while start < end && is_trimmed(text, start) decreases { end - start } {
        start += 1
    }
    // Only in a text that is not UTF-8 can a continuation byte follow a
    // space; that space stays, so the result starts on a boundary.
    while !is_boundary(text, start) decreases { start } {
        start -= 1
    }
    while end > start && is_trimmed(text, end - 1) decreases { end - start } {
        end -= 1
    }
    return slice(text, start, end)
}

/// Whether the byte at offset is one trim removes.
function is_trimmed(text: Text, offset: Int64) -> Bool
effects { pure }
{
    return matches_at(text, offset, " ") || matches_at(text, offset, "\t")
        || matches_at(text, offset, "\n") || matches_at(text, offset, "\r")
}

/// text with each non-overlapping occurrence of target, found from left to
/// right, replaced by replacement.
public function replace(text: Text, target: Text, replacement: Text) -> Text
effects { pure }
requires { byte_length(target) > 0 }
{
    var replaced = ""
    var start = 0
    loop decreases { byte_length(text) - start } {
        match find_from(text, target, start) {
            some(found) => {
                replaced += slice(text, start, found)
                replaced += replacement
                start = found + byte_length(target)
            }
            none => {
                replaced += slice(text, start, byte_length(text))
                return replaced
            }
        }
    }
}

/// The offset after the character at offset.
public function next_boundary(text: Text, offset: Int64) -> Int64
effects { pure }
requires { offset < byte_length(text) && is_boundary(text, offset) }
ensures { result > offset && is_boundary(text, result) }
{
    var next = offset + 1
    while !is_boundary(text, next) decreases { byte_length(text) - next } {
        next += 1
    }
    return next
}

/// The bits set in both a and b.
@intrinsic("int.bit_and")
public function bit_and(a: Int64, b: Int64) -> Int64
effects { pure }

/// The bits set in either of a and b.
@intrinsic("int.bit_or")
public function bit_or(a: Int64, b: Int64) -> Int64
effects { pure }

/// The bits set in exactly one of a and b.
@intrinsic("int.bit_xor")
public function bit_xor(a: Int64, b: Int64) -> Int64
effects { pure }

/// Every bit of value inverted: -value - 1.
@intrinsic("int.bit_not")
public function bit_not(value: Int64) -> Int64
effects { pure }

/// value's bits moved amount places up, zeros entering; bits past the 64th
/// are lost.
@intrinsic("int.shift_left")
public function shift_left(value: Int64, amount: Int64) -> Int64
effects { pure }
requires { amount >= 0 && amount <= 63 }

/// value's bits moved amount places down, copies of the sign bit entering:
/// the floor of value / 2^amount.
@intrinsic("int.shift_right")
public function shift_right(value: Int64, amount: Int64) -> Int64
effects { pure }
requires { amount >= 0 && amount <= 63 }

/// value's bits moved amount places down, zeros entering.
@intrinsic("int.shift_right_logical")
public function shift_right_logical(value: Int64, amount: Int64) -> Int64
effects { pure }
requires { amount >= 0 && amount <= 63 }

/// value without its sign; the least Int64 overflows, as -value does.
public function abs(value: Int64) -> Int64
effects { pure }
ensures { result >= 0 }
{
    if value < 0 { return -value }
    return value
}

/// The smaller of a and b.
public function min(a: Int64, b: Int64) -> Int64
effects { pure }
ensures { result <= a && result <= b && (result == a || result == b) }
{
    if a <= b { return a }
    return b
}

/// The larger of a and b.
public function max(a: Int64, b: Int64) -> Int64
effects { pure }
ensures { result >= a && result >= b && (result == a || result == b) }
{
    if a >= b { return a }
    return b
}

/// value limited to low .. high, both included.
public function clamp(value: Int64, low: Int64, high: Int64) -> Int64
effects { pure }
requires { low <= high }
ensures { result >= low && result <= high }
{
    return min(max(value, low), high)
}

/// value in base 2 to 36, with digits 0-9 and a-z and a leading `-` when it
/// is negative.
public function to_text_base(value: Int64, base: Int64) -> Text
effects { pure }
requires { base >= 2 && base <= 36 }
{
    let digits = "0123456789abcdefghijklmnopqrstuvwxyz"
    // Digits from the last, of a value that is never positive, whose range
    // includes the least Int64.
    var rest = value
    if rest > 0 { rest = -rest }
    var digit = -(rest % base)
    var spelled = slice(digits, digit, digit + 1)
    rest = rest / base
    while rest != 0 decreases { -rest } {
        digit = -(rest % base)
        spelled = slice(digits, digit, digit + 1) + spelled
        rest = rest / base
    }
    if value < 0 { return "-" + spelled }
    return spelled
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
    var upper: Bytes = []
    for byte in to_bytes(text) {
        upper += [if byte is 0x61 .. 0x7B { byte - 0x20 } else { byte }]
    }
    match to_text(upper) {
        some(converted) => { return converted }
        none => { unreachable }
    }
}

/// The integer text spells in base 2 to 36: an optional `-` and digits 0-9
/// and letters of either case, nothing else. none for any other text and for
/// a value outside Int64.
public function to_int_base(text: Text, base: Int64) -> Option<Int64>
effects { pure }
requires { base >= 2 && base <= 36 }
{
    let length = byte_length(text)
    var position = 0
    if starts_with(text, "-") { position = 1 }
    if position >= length { return Option.none }
    // Accumulated as a non-positive number, whose range includes the least Int64.
    let least = -0x8000_0000_0000_0000
    var value = 0
    while position < length decreases { length - position } {
        let digit = digit_value(text, position)
        if digit < 0 || digit >= base { return Option.none }
        if value < (least + digit) / base { return Option.none }
        value = value * base - digit
        position += 1
    }
    if starts_with(text, "-") { return Option.some(value) }
    if value == least { return Option.none }
    return Option.some(-value)
}

/// The value of the digit or letter that is the character at offset, or -1.
function digit_value(text: Text, offset: Int64) -> Int64
effects { pure }
{
    if !is_boundary(text, offset) || !is_boundary(text, offset + 1) { return -1 }
    let character = slice(text, offset, offset + 1)
    return match find("0123456789abcdefghijklmnopqrstuvwxyz", character) {
        some(digit) => digit
        none => match find("0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ", character) {
            some(digit) => digit
            none => -1
        }
    }
}

/// An ordered sequence of values of one type: `[a, b, c]`, `list[index]`,
/// `list + other`, `for element in list { ... }`.
@intrinsic("list")
public type List<T>

/// The number of elements in list.
@stable("bone.prelude.length.list")
@intrinsic("list.length")
public function length<T>(list: List<T>) -> Int64
effects { pure }
ensures { result >= 0 }

/// The element at index, or none when index is not a position in list.
@stable("bone.prelude.get.list")
public function get<T>(list: List<T>, index: Int64) -> Option<T>
effects { pure }
{
    if index >= 0 && index < length(list) {
        return Option.some(list[index])
    }
    return Option.none
}

/// The elements of list from start up to, not including, end.
@stable("bone.prelude.slice.list")
public function slice<T>(list: List<T>, start: Int64, end: Int64) -> List<T>
effects { pure }
requires { start >= 0 && start <= end && end <= length(list) }
ensures { length(result) == end - start }
{
    var part: List<T> = []
    for index in start .. end {
        part += [list[index]]
    }
    return part
}

/// The list of transform applied to each element of list, in order.
public function map<T, U, effects E>(list: List<T>, transform: borrow function(T) -> U effects E)
-> List<U>
effects { E }
ensures { length(result) == length(list) }
{
    var mapped: List<U> = []
    for element in list {
        mapped += [transform(element)]
    }
    return mapped
}

/// The elements of list for which keep holds, in order.
public function filter<T, effects E>(list: List<T>, keep: borrow function(T) -> Bool effects E)
-> List<T>
effects { E }
ensures { length(result) <= length(list) }
{
    var kept: List<T> = []
    for element in list {
        if keep(element) {
            kept += [element]
        }
    }
    return kept
}

/// initial combined with each element of list in turn, from the first:
/// fold([a, b], initial, combine) is combine(combine(initial, a), b).
public function fold<T, A, effects E>(list: List<T>, initial: A,
    combine: borrow function(A, T) -> A effects E) -> A
effects { E }
{
    var combined = initial
    for element in list {
        combined = combine(combined, element)
    }
    return combined
}

/// The elements of list ordered by before, which says whether its first
/// argument comes before its second. Stable: elements for which neither comes
/// before the other keep their order. A bottom-up merge sort: O(n log n)
/// calls of before, in an order fixed by the elements' positions alone.
public function sort_by<T, effects E>(list: List<T>, before: borrow function(T, T) -> Bool effects E)
-> List<T>
effects { E }
ensures { length(result) == length(list) }
{
    let count = length(list)
    var sorted = list
    var width = 1
    while width < count decreases { count - width } {
        var merged: List<T> = []
        var start = 0
        while start < count decreases { count - start } {
            let middle = if count - start > width { start + width } else { count }
            let end = if count - middle > width { middle + width } else { count }
            var left = start
            var right = middle
            while left < middle || right < end decreases { middle - left + end - right } {
                if right < end && (left == middle || before(sorted[right], sorted[left])) {
                    merged += [sorted[right]]
                    right += 1
                } else {
                    merged += [sorted[left]]
                    left += 1
                }
            }
            start = end
        }
        sorted = merged
        width = if count - width > width { width * 2 } else { count }
    }
    return sorted
}

/// An immutable sequence of bytes: `[0x00, 0x61]` where Bytes is expected,
/// `bytes[index]`, `a + b`, `out += [byte]`. A byte is an Int64 from 0 to 255.
@intrinsic("bytes")
public type Bytes

/// The number of bytes in bytes.
@stable("bone.prelude.length.bytes")
@intrinsic("bytes.length")
public function length(bytes: Bytes) -> Int64
effects { pure }
ensures { result >= 0 }

/// The byte at index, or none when index is not a position in bytes.
@stable("bone.prelude.get.bytes")
public function get(bytes: Bytes, index: Int64) -> Option<Int64>
effects { pure }
{
    if index >= 0 && index < length(bytes) {
        return Option.some(bytes[index])
    }
    return Option.none
}

/// The UTF-8 encoding of text: its bytes, in constant time.
@intrinsic("text.to_bytes")
public function to_bytes(text: Text) -> Bytes
effects { pure }
ensures { length(result) == byte_length(text) }

/// The text bytes encode when they are well-formed UTF-8 (shortest
/// encodings of scalar values, no surrogates, nothing above U+10FFFF), else
/// none.
@stable("bone.prelude.to_text.bytes")
@intrinsic("bytes.to_text")
public function to_text(bytes: Bytes) -> Option<Text>
effects { pure }

/// The bytes from start up to, not including, end.
@stable("bone.prelude.slice.bytes")
@intrinsic("bytes.slice")
public function slice(bytes: Bytes, start: Int64, end: Int64) -> Bytes
effects { pure }
requires { start >= 0 && start <= end && end <= length(bytes) }
ensures { length(result) == end - start }

/// The least position at or after start where the bytes of needle occur,
/// or none.
@stable("bone.prelude.find_from.bytes")
@intrinsic("bytes.find_from")
public function find_from(bytes: Bytes, needle: Bytes, start: Int64) -> Option<Int64>
effects { pure }
requires { start >= 0 && start <= length(bytes) }

/// The first position where the bytes of needle occur, or none.
@stable("bone.prelude.find.bytes")
public function find(bytes: Bytes, needle: Bytes) -> Option<Int64>
effects { pure }
{
    return find_from(bytes, needle, 0)
}

/// Whether path is a path relative to a directory capability: "" for the
/// directory itself, or components joined by single `/` bytes, each 1 to 255
/// bytes, not `.` or `..`, with no `/`, `\` or NUL byte; at most 4096 bytes.
public function valid_path(path: Text) -> Bool
effects { pure }
{
    let bytes = to_bytes(path)
    let count = length(bytes)
    if count > 4096 { return false }
    if count == 0 { return true }
    var start = 0
    for index in 0 .. count + 1 {
        if index == count || bytes[index] == 0x2F {
            let size = index - start
            if size == 0 || size > 255 { return false }
            if bytes[start] == 0x2E && (size == 1 || (size == 2 && bytes[start + 1] == 0x2E)) {
                return false
            }
            start = index + 1
        } else if bytes[index] == 0x5C || bytes[index] == 0x00 {
            return false
        }
    }
    return true
}

/// The scalar value the character at offset encodes, or 65533 (U+FFFD) when
/// its bytes are not the shortest UTF-8 encoding of a scalar value.
public function code_point_at(text: Text, offset: Int64) -> Int64
effects { pure }
requires { offset < byte_length(text) && is_boundary(text, offset) }
ensures { result >= 0 && result <= 0x10FFFF }
{
    let bytes = to_bytes(text)
    let count = next_boundary(text, offset) - offset
    let lead = bytes[offset]
    var value = 0
    var least = 0
    if count == 1 && lead < 0x80 {
        return lead
    } else if count == 2 && lead >= 0xC0 && lead <= 0xDF {
        value = lead - 0xC0
        least = 0x80
    } else if count == 3 && lead >= 0xE0 && lead <= 0xEF {
        value = lead - 0xE0
        least = 0x800
    } else if count == 4 && lead >= 0xF0 && lead <= 0xF7 {
        value = lead - 0xF0
        least = 0x10000
    } else {
        return 0xFFFD
    }
    // The bytes after the lead are continuation bytes, 10xxxxxx.
    for index in offset + 1 .. offset + count {
        value = value * 64 + bytes[index] - 0x80
    }
    if value < least || value > 0x10FFFF || (value >= 0xD800 && value <= 0xDFFF) {
        return 0xFFFD
    }
    return value
}

/// code_point_at of every character of text, in order.
public function code_points(text: Text) -> List<Int64>
effects { pure }
{
    var values: List<Int64> = []
    var offset = 0
    while offset < byte_length(text) decreases { byte_length(text) - offset } {
        values += [code_point_at(text, offset)]
        offset = next_boundary(text, offset)
    }
    return values
}

/// The text of the one scalar value value.
public function code_point_text(value: Int64) -> Text
effects { pure }
requires { value >= 0 && value <= 0x10FFFF && (value < 0xD800 || value > 0xDFFF) }
{
    var bytes: Bytes = []
    if value < 0x80 {
        bytes = [value]
    } else if value < 0x800 {
        bytes = [0xC0 + value / 64, 0x80 + value % 64]
    } else if value < 0x10000 {
        bytes = [0xE0 + value / 4096, 0x80 + value / 64 % 64, 0x80 + value % 64]
    } else {
        bytes = [0xF0 + value / 262144, 0x80 + value / 4096 % 64, 0x80 + value / 64 % 64,
            0x80 + value % 64]
    }
    match to_text(bytes) {
        some(text) => { return text }
        none => { unreachable }
    }
}

/// Associations from keys to values, each key at most once, in the order
/// the keys were first inserted: `[key: value]`, `map[key]`,
/// `for (key, value) in map { ... }`. Keys are compared with `==`.
@intrinsic("map")
public type Map<K, V>

/// The number of entries in map.
@stable("bone.prelude.length.map")
@intrinsic("map.length")
public function length<K, V>(map: Map<K, V>) -> Int64
effects { pure }
ensures { result >= 0 }

/// The value map holds for key, or none when it holds none.
@stable("bone.prelude.get.map")
@intrinsic("map.get")
public function get<K, V>(map: Map<K, V>, key: K) -> Option<V>
effects { pure }

/// map without the entry for key; the other entries keep their order.
@intrinsic("map.remove")
public function remove<K, V>(map: Map<K, V>, key: K) -> Map<K, V>
effects { pure }
ensures { length(result) <= length(map) }

/// The keys of map, in insertion order.
public function keys<K, V>(map: Map<K, V>) -> List<K>
effects { pure }
ensures { length(result) == length(map) }
{
    var found: List<K> = []
    for (key, _) in map {
        found += [key]
    }
    return found
}
```)

#status-table((
  ([`module`, multi-file modules, `use` of one declaration or a group, import cycles], [Implemented]),
  ([`public` and `private`], [Implemented]),
  ([Directory packages], [Implemented]),
  ([Path dependencies between packages: `bone.package` manifest, `use dependency.module.Name`, coherence of implementations], [Implemented]),
  ([Semantic identities, `@stable`], [Implemented]),
  ([Prelude written in Bone, providing `Option`], [Implemented]),
  ([Text functions, `List` and `Map` in the prelude; `@intrinsic`; several declarations of `length` and `get`], [Implemented]),
  ([Host capability declarations in the prelude], [Implemented]),
))

= Execution

== Execution limits <execution-limits>

The checked program is lowered to one typed intermediate representation. The intermediate representation, the compilation API, the compiler's resource limits, and the analyses behind the checks (such as tracking which capability parameter a value may derive from, and the table of contract obligations) are internal to the compiler and documented with its code.

Execution is bounded by three limits: steps, call depth and memory. `bone run` and `bone test` accept `--max-steps=N`, `--max-depth=N` and `--max-memory=N`. Exceeding a limit is a runtime error. Decided by the owner on 2026-12-19.

*Step limit.* `--max-steps=N`, a positive decimal number, limits the steps a run takes; with `bone test` it limits each test. A step is one unit of the engine's fuel, about one WebAssembly instruction. Without the option the limit is 160,000,000,000 steps. Exceeding it is `BONE-RUNTIME-STEP-LIMIT` with the message `step limit exceeded`, reported at the entry point's declaration, or at the test for `bone test`, since the engine does not say where it stopped. The number of steps a program takes depends on the code the compiler emits for it, and may change when that code changes. Decided by the owner on 2026-12-20. N is from 1 through the largest `Int64`, 9,223,372,036,854,775,807 (2^63 − 1); a larger value is a usage error (exit status 2). Decided by the owner on 2026-12-20.

*Call depth.* `--max-depth=N`, a decimal number from 1 through 1,000,000, limits how many calls may be active at once; without the option the limit is 10,000. Exceeding it is `BONE-RUNTIME-CALL-DEPTH-LIMIT`.

*Memory limit.* `--max-memory=N` sets a memory limit of N MiB, a decimal number from 1 through 4096: a MiB is a whole number of 64 KiB WebAssembly pages, and 4096 MiB is all a WebAssembly memory can address (@wasm). The module's memory may not grow beyond N MiB, below the maximum the module declares. Exceeding the limit is `BONE-RUNTIME-VALUE-LIMIT` with the message `memory limit exceeded`. It is reported at the entry point, or at the test for `bone test`, as the step limit is. The limit bounds the data a run holds at once, not the data it has built (@collection-values). Without the option the memory may grow to the module's maximum. Decided by the owner on 2026-12-16. The message and its report at the entry point stand. Decided by the owner on 2026-12-19.

== Entry points <entry>

An application has exactly one entry point, a public function marked `@entry`, with no type parameters and a declared row. An `@entry` function that is not public, has type parameters, has no body or has no declared closed row is `BONE-ENTRY-001`, and is not counted as an entry point. Each valid `@entry` function after the first, in package order, is `BONE-ENTRY-002`. Decided by the owner on 2026-12-20. Its result is `()` or `Int64`. A `()` result means exit status 0; an `Int64` result from 0 to 255 is the exit status, and any other value is an error rather than a wrapped status. Nothing prints the returned value. Libraries and test packages need no entry point.

*Exit status.* The entry point chooses the exit status with its result: `()` is status 0, an `Int64` from 0 to 255 is that status, and any other `Int64` is `BONE-RUN-002` with status 1. A runtime error or an unhandled failure is status 1. This is the same for `bone run`, `bone run module.wasm` and `main` in `host/bone.mjs` (@wasm). A tool that recovers from an error and still wants to say so returns a status of its own, as `return if skipped == 0 { 0 } else { 3 }` does, and reports the error with `ErrorConsole` (@host). The entry point stays an ordinary function: no prelude `ExitStatus` type and no `fails<Exit>`. Decided by the owner on 2026-12-14.

The entry point's parameters are the program's inputs, and every one is owned. The host supplies each parameter whose type is one of the six prelude capabilities it knows (@host). Every other parameter has a data type, any data type, and is bound to a program argument: the arguments given after `--`, in order, go to the data parameters in declaration order. Capability and data parameters may be mixed. No type is special, so an entry point is declared like any other function and can be called by tests like one.

- *How an argument is written.* An `Int64` is written in decimal, by the rules of the prelude's `to_int`, or as `0x` and hexadecimal digits, `0x7f`, after the optional `-`. A `Bool` is `true` or `false`. A `Text` is the argument exactly as given. A `Bytes` is a list of bytes, each written as an `Int64` is, from 0 to 255: `[0x00, 0x61]`, `[]`. A value of any other type is written in Bone literal syntax and read as a value of the parameter's type: `Point { x = 1, y = 2 }` (fields in any order, each once), `Shape.circle(2)`, `Option.some(4)`, `[1, 2]`, `[]`, `["a": 1]`, `[:]`, `(1, true)`, `Count(3)` for a distinct or refined type. Inside such a value a text is quoted, with the escapes of a text literal (@lexical). This is the form in which values appear in diagnostics, so a value a diagnostic showed can be passed back as it was shown. Only literals and constructors are read: no function is called and no effect is performed.
- *Refinements* are checked by the program when it starts, before the entry point's body runs: an argument for a refined type, or holding one, must satisfy its predicate. The refined values are checked in parameter order, and within an argument depth first in the order the value holds them (a record's fields and a variant's payload in declaration order, a list's items and a map's entries in order, a map entry's key before its value), each one's representation before the refined value itself. The first that does not hold is a runtime error, `BONE-RUNTIME-REFINEMENT-VIOLATION`, reported at the entry point's declaration with the message `argument N for 'name: Type': the predicate of R does not hold`, where N is the argument's position among the data parameters, counted from 1, and R is the refined type. A predicate that fails while it is evaluated is that runtime error instead. A value of a generic refined type cannot be given as an argument.
- *Arity.* The number of arguments must equal the number of data parameters, except that a final `List<T>` parameter takes all remaining arguments, none or many, each read as a `T`. A program that wants its arguments as plain text declares `arguments: List<Text>`.
- *Bad arguments.* A wrong number of arguments, or an argument that does not parse or has the wrong type, is a usage error: `bone run` exits with status 2 and a message naming the parameter, and the program does not start. With `--diagnostic-format=json` the message is a `bone.cli-error` object of kind `usage`.

#listing([An entry point with data parameters. `bone run invoice.bone -- 7200 500 "Customer { name = \"Ada\", vip = true }"` prints `6700`; with `x` as the second argument it exits with status 2 and `bone: argument 2 ('x') for 'discount: Int64': expected an Int64 at offset 0`.], ```bone
module invoice

record Customer {
    name: Text,
    vip: Bool,
}

@entry
public function launch(console: capability Console, subtotal: Int64, discount: Int64, customer: Customer) -> ()
effects { console.write<console> } {
    console.write(to_text(subtotal - discount) + "\n")
}
```)

== Host profile <host>

`bone run` supplies these capabilities, and the program arguments as the entry point's data parameters (@entry). The standard prelude declares `Console`, `ErrorConsole`, `Configuration`, `ReadDirectory`, `Directory` and `Authority` with exactly these operations (@prelude), so a program uses them without declaring them. The host recognizes an entry point's capability parameter by its type, which MUST be one of those six prelude capabilities. A program that declares its own capability with one of these names hides the prelude's, as a module's own `Option` does; it is an ordinary capability of that program, which `bone run` does not supply, whatever its operations. An entry point that takes a capability parameter of any other type does not start (`BONE-RUN-003`): the program builds the capabilities it implements itself (@interfaces). The host checks every grant and reads every argument before any Bone code runs; the program then checks the refined values among the arguments (@entry).

*Roots.* A parameter of type `capability Directory` or `capability ReadDirectory` is a _root_. `--dir=NAME=PATH` grants the directory at `PATH` to the root parameter named `NAME`. Every root MUST be granted exactly once, and every `--dir` MUST name a root; the order of the options has no meaning. `PATH` is resolved once, before the program starts, following symbolic links, and MUST name a directory the host can open. From then on the root is that directory, even if it is renamed. The parameter's type decides the access: nothing can be written through a `ReadDirectory` root, whatever the file system would allow. A missing, unknown or repeated grant, a malformed `--dir`, and a `PATH` that is not an openable directory are usage errors: `bone run` exits with status 2 and the program does not start, as for bad arguments (`bone: no --dir for the parameter 'source: capability ReadDirectory'`, `bone: --dir=out names no Directory or ReadDirectory parameter of launch`, `bone: --dir=source is given more than once`, `bone: --dir=source=src: not a directory`). Roots are bound by name, so the command line reads like the signature. Decided by the owner on 2026-12-14.

#spec-table(
  (1.5fr, 2fr),
  ([Operation], [Behavior]),
  (
    ([`Console.write(value: Text) -> ()` \ `effects { console.write<Self> }`], [Writes the bytes to standard output, with no added newline.]),
    ([`ErrorConsole.write(value: Text) -> ()` \ `effects { error_console.write<Self> }`], [Writes the bytes to standard error, with no added newline.]),
    ([`Configuration.read(key: Text) -> Option<Text>` \ `effects { configuration.read<Self> }`], [The value given with `--config=KEY=VALUE`, or `Option.none`. The process environment is never consulted.]),
    ([`Authority.share() -> capability Authority` \ `effects { pure }`], [Another `Authority`. The module implements it; the host serves no operation of `Authority` and supplies one to every parameter that takes it.]),
    ([`read_text`, `read_bytes`], [The contents of the regular file at `path`, unchanged and not validated.]),
    ([`entries`], [One `Entry` for each name in the directory at `path` except `.` and `..`, ordered by name, bytewise.]),
    ([`kind`, `exists`], [What `path` names, or `Option.none` and `false` when it names nothing.]),
    ([`subdirectory`], [A capability for the directory at `path`, with the receiver's access.]),
    ([`read_only`], [A `ReadDirectory` for the receiver's directory.]),
    ([`write_text`, `write_bytes`], [Creates the regular file at `path`, or replaces its contents, with exactly these bytes.]),
    ([`create_directory`], [Creates the directory at `path`.]),
  ),
)

The last rows are the operations of `ReadDirectory` and `Directory` (@host-files); `Directory` has all of them, `ReadDirectory` those that only read. There is no console input, network, clock, randomness or environment in the host profile, and a file is reachable only through a root (@host-files). A program whose entry point needs other capabilities is hosted by a WebAssembly host that provides the imports (@wasm).

*Standard error.* `ErrorConsole` is a capability of its own, not an operation of `Console`, so a function handed standard output cannot write to standard error, and a Bone implementation of `Console` is unaffected. Decided by the owner on 2026-12-14. Standard error is shared with the driver: what a program writes with `ErrorConsole` comes before any runtime error the driver prints. With `--diagnostic-format=json` the program's writes go to neither stream: they are the base64 fields `console` and `error_console` of the `bone.run-result` object (@diagnostics).

```text
bone run [--diagnostic-format=human|json] [--max-steps=N] [--max-depth=N]
        [--max-memory=N] [--config=KEY=VALUE ...] [--dir=NAME=PATH ...]
        <file.bone|package|module.wasm> [-- arguments...]
```

Given a module that `bone build` wrote, `bone run` runs it as built, with the same arguments, directories, limits, output, exit status and diagnostics as `bone run` on the program it was built from. Diagnostics name that program, whose source the module carries.

== Files and directories <host-files>

*Paths.* The `path` of an operation is a `Text` relative to the capability's directory. `""` names the directory itself; any other path is one or more components joined by single `/` bytes. A component is 1 to 255 bytes, is not `.` or `..`, and contains no `/`, `\` or NUL byte; a path is at most 4096 bytes. `valid_path(path)` is exactly this rule. Every operation `requires` it, and the writing operations also require `path != ""`, so an absolute path, `..`, `a//b` or `a/` is a defect (`BONE-RUNTIME-REQUIRE-VIOLATION` at the call) and never reaches the host. A path that comes from outside the program can be tested with `valid_path` first.

*Resolution.* The host resolves a path one component at a time from the capability's directory. Every component but the last MUST name a directory that is not a symbolic link; the last is looked up without following a symbolic link. A missing component fails with `not_found`, a component that is not a directory with `not_a_directory`, and a symbolic link on the path with `symbolic_link`, except that `kind`, `exists` and `entries` report a final symbolic link as `EntryKind.link`. No symbolic link below a root is ever followed, so no path reaches a file outside the root through one. Decided by the owner on 2026-12-14. Hard links are not detected, and on a case-insensitive file system two texts may name one file.

*Errors.* Every error holds the `path` the operation was given, never a host path, so a message is the same on every machine.

#spec-table(
  (1fr, 2.6fr),
  ([Error], [When]),
  (
    ([`not_found`], [A component does not exist; for a write or `create_directory`, a parent does not.]),
    ([`already_exists`], [`create_directory` on a path that names anything.]),
    ([`not_a_file`], [Reading or writing a path that names a directory, device, socket or FIFO. A file that is not regular is never opened.]),
    ([`not_a_directory`], [`entries` or `subdirectory` on something other than a directory, or a component before the last that is not one.]),
    ([`symbolic_link`], [A symbolic link on the path, other than the final one that `kind`, `exists` and `entries` report.]),
    ([`denied`], [The operating system refused access.]),
    ([`too_large`], [Reading a file longer than 64 MiB (67,108,864 bytes); the size is checked before reading.]),
    ([`other`], [Any other failure of the operating system; `reason` is the host's description and is not stable across hosts.]),
  ),
)

`kind` and `exists` report a missing name, or a missing directory on the way to it, as `Option.none` and `false`; they fail only when the path cannot be followed. A write is not atomic: a failed write may leave a partial file. Files are created with mode `0666` and directories with `0777`, less the process's umask.

*Attenuation.* `read_only()` and `subdirectory(path)` return a new capability, minted by the host, whose authority derives from the receiver (@wrappers): an effect performed on it counts as an effect on the receiver's source, as a wrapper's does. The receiver is borrowed, so a program keeps its `Directory` and can give a library a `ReadDirectory` of one subdirectory. `subdirectory` fails unless `path` names a directory; operations through the new capability resolve their paths from that directory and cannot reach above it. Decided by the owner on 2026-12-14. A program may implement `ReadDirectory` or `Directory` in Bone (@interfaces), as a fixed tree in a test for example; its `subdirectory` can only fail, since a capability written in Bone cannot mint one that derives from `Self`.

*Limits.* The texts, bytes and entries a host operation returns count against the memory limit (@execution-limits).

#listing([A tool with two roots. `bone run bundle.bone --dir=source=notes --dir=target=out` writes `out/bundle.txt` and exits with 0, or with 3 when it skipped a file it may not read. If `out/bundle.txt` is a directory, the run stops with `unhandled failure: FileError.not_a_file("bundle.txt")` at the call of `write_text`.], ```bone
module bundle

@entry
public function bundle(source: capability ReadDirectory, target: capability Directory,
    errors: capability ErrorConsole) -> Int64
effects { filesystem.read<source>, filesystem.write<target>, error_console.write<errors>, fails<FileError> }
{
    let found = try source.entries("")
    var bundled = ""
    var skipped = 0
    for entry in found {
        if entry.kind == EntryKind.file {
            bundled += try source.read_text(entry.name) recover {
                denied(path) => {
                    errors.write("skipped " + path + "\n")
                    skipped += 1
                    ""
                }
                error: FileError => { fail error }
            }
        }
    }
    try target.write_text("bundle.txt", bundled)
    return if skipped == 0 { 0 } else { 3 }
}
```)

== Runtime errors <runtime-errors>

A defect (@defects) or an exhausted limit stops the run: nothing is caught, unwound into user code or retried. `bone run` prints the error, with its code and `file:line:column`, to standard error and exits with status 1. The location is always in the program's source: a runtime error whose place is in the prelude's own code --- a violated `requires` (@text), an overflow, an index out of range, an exhausted limit --- is located at the call that entered the prelude, the innermost call made from the program's code that is still running. So an overflow in a lambda that `sort_by` calls is located in the lambda, and the call depth limit met when `sort_by` calls it is located at the call of `sort_by`. The message is the error's own. Codes include precondition, postcondition, `fails`, refinement, loop invariant and loop measure violations, `panic`, overflow, division by zero, an index out of range (`BONE-RUNTIME-INDEX-OUT-OF-RANGE`), a byte out of range (`BONE-RUNTIME-BYTE-OUT-OF-RANGE`), a missing map key (`BONE-RUNTIME-KEY-NOT-FOUND`), reaching `unreachable`, and each exhausted limit. A failure that reaches the host is reported the same way (@unhandled). The message is printed whole: a `panic` message, the rendering of an unhandled failure and every other message that includes program text are never shortened, so a multi-byte character is never split. With `--diagnostic-format=json` the message is one JSON string.

== WebAssembly <wasm>

The WebAssembly backend, written in Bone, compiles the checked program's typed representation construct by construct, and `bone run` and `bone test` run every program as the module it builds. The program corpus, the examples and the conformance program check the standard output, standard error and exit status of the programs it builds. The model in brief (the design and module interface are in `docs/wasm-backend.md`):

- *Instances.* Generic functions are monomorphized from the entry point; trait calls are resolved statically.
- *Values.* Every Bone value is one Wasm `i64`: integers and Booleans directly, everything else as a pointer to a heap object (text, bytes, records, tuples, enums, function values, lists, maps). Bytes have the representation of text, `[length: i64][bytes…]`, so `to_bytes` returns its argument. Every heap object carries a count of the references to it, kept in a header before the address the value holds, so the layout of the object itself is the one `docs/wasm-backend.md` gives. Copying a value that something may keep adds a reference; dropping a variable, a field or a temporary removes one. A lambda's value is a function value whose receiver is an immutable object holding its captured values (`docs/wasm-backend.md`); no function value crosses the module interface, which a lambda does not change. Records, tuples, enum values and function values are immutable objects; texts, bytes, lists and maps may be extended or written in place under the rules of @runtime-representation. Decided by the owner on 2026-12-14.
- *Mutation.* `var` locals are Wasm locals; assigning through a place writes each object along the path in place when the place alone holds it and a one-level copy otherwise (@runtime-representation); an `inout` argument is passed through a cell that is written back when the call returns; for a call that cannot fail, a whole local passed `inout` gives its reference to the cell, so the callee holds the value alone.
- *Memory.* One exported linear memory. An object whose last reference is removed is freed, and what it refers to loses a reference in turn; freed memory is reused before memory grows. Freeing a value of any depth takes no Wasm stack. The heap is reset at the start of each entry call. Exhausting memory is a runtime error, `BONE-RUNTIME-VALUE-LIMIT` with the message `memory limit exceeded`, reported at the entry point. Decided by the owner on 2026-12-14. The memory is a 32-bit memory whose maximum is 65,536 pages (4 GiB), all it can address; `--max-memory=N` lowers the limit for a run to N MiB (@execution-limits). Decided by the owner on 2026-12-16.
- *Contracts* are checked where @evidence-status says.
- *Capabilities.* A capability value is an object of two words followed by its data fields: the capability it was built as, its payload, which is the host's handle, the wrapper's source or nothing, and then one word per data field, in declaration order, as a record holds its fields. An `Authority` holds the handle the host gave for it, or none when the module of tests made it for a test; `share` is compiled into the module, never imported. Decided by the owner on 2026-12-23. A call through an interface compares the first word with each implementation's and calls that implementation's operation, or the host import when the program's entry point takes a parameter of that interface (@interfaces).
- *Failure as an effect.* `fail`, and a guard whose condition holds, record the error in internal globals and return; after every call that can fail the caller tests them before reading the result or writing back `inout` arguments, and branches to the `recover` arms or to its own failure exit. No Wasm exception handling is used.
- *Runtime errors.* A runtime error stores its code, source span and message in exported globals and traps; the host reads them and reports the error (@runtime-errors).
- *Host.* A host-provided capability operation is an import in module `bone` named `Capability.operation`; only reachable operations are imported. `bone run` serves them with the host profile and its admission checks (@host). The exported entry point takes the handles of its capability parameters and boxes each into a capability value; it gets each data parameter from the import `bone:argument`, which the host serves with the value in the module's representation; `bone run` reads it from the program arguments (@entry). The module then checks the refined values among the arguments itself, in the order and with the failure @entry gives, so a host only places values.

`bone build <package> -o out.wasm` writes a module; `bone run` and `bone test` compile in memory and execute, and `bone run out.wasm` runs a module that `bone build` wrote. Besides its code, such a module has a custom section named `bone` that describes its program: the entry point's parameters and their types, the source files' paths and line table for locating failures, and its stack frame size, but not the program's source. `bone run` runs a built module from that description alone, and, given a program, builds the same module in memory and runs it the same way. `bone build` refuses an entry point that takes a capability other than `Console`, `ErrorConsole`, `Configuration`, `ReadDirectory`, `Directory` and `Authority`; a module's roots are granted when it runs, with `--dir` as for a program. The compiler that builds modules is written in Bone (`compiler/`): `bone` embeds it, built from the current sources by a seed, a module of the compiler committed with them, and the embedded compiler checks a program and reports its diagnostics for `bone check`, `bone build`, `bone run` and `bone test` before it builds the module, and formats the source files for `bone fmt`. The embedded compiler reads a package's source files following symbolic links, as a package's path is followed (@packages): the host resolves the path of each package, the root's and each dependency's, before the compiler sees it, so the compiler knows a package by the path it resolves to, adding no operation to the language; the rule that no symbolic link below a root is followed (@host-files) governs a program's roots, not the compiler's reading of the sources it is given. The host serves the embedded compiler, and no other program, two capabilities that `compiler/` declares: one that resolves package paths, and one that runs the modules `bone` builds to try a program's functions. Decided by the owner on 2026-12-21. A module names its source files by normalized paths (`x.bone`, not `./x.bone`). Decided by the owner on 2026-12-20. The backend written in C and Binaryen were removed when the compiler in Bone first built itself, decided by the owner on 2026-12-19. There is no optimizer yet, so `bone build`, `bone run` and `bone test` refuse `-O`, decided by the owner on 2026-12-16; it is a usage error (exit status 2). Every build has the backend. The module interface is stable (version 3; version 2 extended version 1, and version 3 changes only the WebAssembly features a module may use, so a host of version 3 runs all three): the entry export under its Bone name, its memory and allocator, the failure globals and the numbered failure codes, the imports `bone:argument`, `Console.write`, `ErrorConsole.write`, `Configuration.read` and one `ReadDirectory.<operation>` or `Directory.<operation>` per operation the program can reach, and the description's format are specified in `docs/wasm-backend.md` (Module interface). An import of an operation that can fail returns an object `[tag][value]`: tag 0 with the result, or tag k with an error of the k-th error type of its row, which the module makes the call's failure exactly as a `fail` at the call would (@host-failure). A host needs no WASI. `host/bone.mjs`, one dependency-free ES module, is such a host for Node.js and browsers: it reads the description, converts JavaScript values to the entry point's parameter types, serves `Console`, `ErrorConsole`, `Configuration` and directories (as Node paths, or as `Map`s from paths to bytes for browsers and tests), throws a failure with the code, message and source location `bone run` reports, and with `main` returns the exit status `bone run` would use (@entry). It takes no memory limit: the WebAssembly API cannot lower the maximum of a memory a module defines, so a module's memory may grow to the maximum it declares. Decided by the owner on 2026-12-16.

A module of version 3 may use the WebAssembly 2.0 feature set (sign-extension operators, non-trapping float-to-int conversions, multi-value, bulk memory, reference types and fixed-width SIMD, besides exported mutable globals), tail calls and exception handling with `exnref`, so a host's engine must accept all of them; `docs/wasm-backend.md` (Module interface) lists the minimum engines. Allowing a feature does not mean using it: the back end uses one where it is measured to pay, today `memory.copy` and `memory.fill`, and using exception handling for failure would change the rule above that none is used. A module that adopts tail calls or exception handling keeps version 3. Decided by the owner on 2026-12-16.

== Representation and in-place update <runtime-representation>

Values are immutable (@value-semantics), and the WebAssembly back end avoids copying them when no copy can be observed. A text, bytes, a record, tuple or enum value, a function value, a list or a map is a heap object that carries a count of the references to it (@wasm), and copying the value, by reading it out of a variable, passing it or storing it, adds a reference. A write through a place first makes every object on the path held by that place alone, copying it (one level, not what it refers to) when its reference count is above one, and then writes in place; `xs += more` appends in place when the place alone holds the storage and it has room, doubling the room as needed. `p += e` on a text or bytes extends its bytes in place, doubling their room as needed, when the place alone holds them and the right-hand side cannot assign to the variable the place is in (the compiler decides this statically; otherwise it builds a new text, so `p += e` is always the old `p` followed by `e`). The layout of lists and maps is in `docs/wasm-backend.md`. Decided by the owner on 2026-12-14.

A value never refers to itself, directly or through other values. A value is built only from values that already exist, and a write in place stores only into an object that nothing but the written place holds: the value being stored was computed before the write, so if it held that object the object's count would be above one and the write would go to a copy. Counting references therefore frees every value the program can no longer reach.

== Limits of the data layer <data-gaps>

- An `inout` argument is copied once in each call that writes it, when the call can fail, when the argument is part of a variable (`inout order.items`), or when the callee's contract takes `old(…)` of it other than as the argument of `length` or `byte_length`: appending one element per such call is quadratic over many calls.
- A map key whose type nests maps keyed by values of its own type is compared and hashed with one walk on the Wasm stack per level of that nesting, a stack sized from the call-depth limit, so keys nested that way several hundred thousand levels deep can exhaust it, which is reported as an internal error (`docs/wasm-backend.md`, Limits). Every other value of any depth is compared, hashed and rendered with a work stack in memory.
- Memory freed during an entry call is reused but never returned to the host: a WebAssembly memory does not shrink, so the module keeps the size its largest moment needed until the instance is discarded.
- Nesting `for` loops, `while` loops and quantifiers about 20 deep makes compilation very slow, as it already did for `while`. A chain of more than about 250 `+` terms, or of any other binary operator, field access or call, exceeds the compiler's semantic traversal limit (`BONE-RESOLVE-004`).

== Commands

#spec-table(
  (1.2fr, 2.6fr),
  ([Command], [Purpose]),
  (
    ([`bone check`], [Parse and check a file or package; report diagnostics.]),
    ([`bone run`], [Build the program's WebAssembly module and run its entry point, or run a module `bone build` wrote.]),
    ([`bone test`], [Build the package's module of tests and run every `test` of the package, not of its dependencies; JSON results with `--diagnostic-format=json`.]),
    ([`bone build`], [Write a WebAssembly module.]),
    ([`bone fmt`], [Format to the canonical form (@canonical).]),
    ([`bone contracts`, `bone diff`, `bone show`, `bone patch`, `bone merge`, `bone merge-file`], [Contract tooling (Chapter 11).]),
    ([`bone inspect`], [Print the checked program as JSON, as a debugging aid (@inspection).]),
  ),
)

#status-table((
  ([Execution limits: steps, call depth, memory], [Implemented]),
  ([`@entry`, capability and typed data parameters bound to program arguments, exit status], [Implemented]),
  ([Host profile: `Console`, `ErrorConsole` and `Configuration`, declared in the prelude], [Implemented]),
  ([Directories: `ReadDirectory`, `Directory` and `--dir`, in `bone` and `host/bone.mjs`], [Implemented]),
  ([WebAssembly backend in Bone, embedded in `bone` and built from a seed: `bone build`, `bone run`, `bone test`], [Implemented]),
  ([An optimizer (`-O`)], [Not supported]),
  ([In-place update of lists, maps and texts], [Implemented]),
  ([Memory reclamation within an entry call; bounded memory for bounded live data], [Implemented]),
  ([Hashed map lookup, insertion and update], [Implemented]),
  ([No copy for every `inout` argument], [Not supported (known gap, @data-gaps)]),
  ([Stable module interface; self-describing built modules], [Implemented]),
  ([Refined entry arguments checked by the program], [Implemented]),
  ([JavaScript host for built modules (`host/bone.mjs`)], [Implemented]),
))

= Contract tooling <tooling>

The contract tools are part of the language's purpose: they let a reader, human or agent, work from contracts, and let a change be proposed, reviewed and merged as a change to declarations. They operate on checked packages, and they match declarations by identity (@identity).

== Targets and fingerprints <declaration-targets>

A _target_ names one top-level declaration in one of these forms:

- `module::name`, for example `bank.account::withdraw`, optionally preceded by the declaration kind (`function bank.account::withdraw`) to disambiguate;
- `stable:token`, for a declaration with `@stable("token")`;
- `sem:1:` followed by the 32-digit semantic identity.

A declaration's text is its canonical source including the `///` comments directly above it. Its _fingerprint_ is the first 16 hexadecimal digits of the SHA-256 of that text, printed as `fp:…`. Formatting never changes a fingerprint; any other edit does.

== `bone contracts` <bone-contracts>

`bone contracts <package>` prints the package with every implementation removed: type declarations in full; for every function, capability operation and trait method its documentation, signature, effects (including `fails<E>`), `authority`, `requires`, `ensures` and `fails`; refined types with their predicates. A capability is shown with its interface, its source, its data fields and its operations. By default it shows public declarations and what their shown text depends on (below); `--all` shows everything. It never lists the prelude, which is the same for every program (@prelude). `--stats` reports the size of the view against the source how many public functions state a postcondition, how many `ensures nothing`, how many state a `fails` block and how many a `writes` clause, and names the functions that `ensures nothing` (@empty-contracts). Decided by the owner on 2026-12-25. The view shows a declared `writes` clause as written. A function shown that has an `inout` parameter and no `writes` clause, a private one under `--all`, is preceded by its inferred write set as a comment, `// writes { x.a }`, or `// writes { }` when it writes nothing, so the frame of every function is shown whether or not it is declared. Decided by the owner on 2026-12-25. `--targets` precedes every declaration with a comment giving its target, identity and fingerprint, so a patch can be written without opening bodies:

```text
// function bank.account::withdraw  sem:1:3eabaf7c0d73dc38fa2b0bc8233aa013  base fp:8256822041afb648
```

When the root's manifest has boundary lines (@boundaries), every view begins with them (after the line that names a seed, @evidence-status), the lines that govern the root package: each as a `//` comment, in the manifest's order and in canonical form, `confine` or `deny`, the capabilities separated by `, `, `to` or `in`, and the places separated by `, `, a directory in double quotes. A blank line follows them. Decided by the owner on 2026-12-19.

```text
// confine Directory to app
// deny Directory, ReadDirectory in ui.*
```

`--evidence` runs each function shown that states a contract on its test calls and on generated inputs and precedes it with one `// evidence:` line saying whether its contract held (@evidence-status). With `--stats` it also counts the functions whose contract held, and how many of those state no `ensures` condition, those whose contract broke, that stopped on a defect or that were not run, and those no test calls: `contracts: 22 functions with a contract: 8 held (2 without ensures), 7 broken, 1 stopped on a defect, 6 not run; 15 not called by a test`. The rest of the view is unchanged. `--seed N` draws other generated inputs (@diff-inputs); without `--evidence` it changes nothing.

=== Who can reach a capability <contracts-authority>

`bone contracts --authority <package> [capability…]` prints, instead of the view, one entry per capability that a declaration of the program declares or holds (@boundaries), the prelude's among them, or per capability named, each named as a manifest line names it (@boundaries). Entries are in byte order of their names. Each entry is a line `capability NAME`, then these lines, indented by two spaces, each left out when it does not apply:

- `declared in: module`, or `declared in: the prelude`;
- `source: capability S` for a wrapper, `implements: I` for an implementation, `implemented by: C, …` for an interface, and `data: f: T, …` for a capability with data fields;
- `boundary:` and each manifest line that names it, with its place (`bone.package:3: confine Directory to app`), or `boundary: none` when no line names it;
- `held in:` the modules of every package of the program but the prelude in which a declaration holds it, in byte order, each followed by the number of its declarations that do, in parentheses;
- `wrapped by: W, …`, the capabilities whose source has its type;
- `minted by:` and `narrowed by:` (@wrappers), each followed by the functions and operations that do so, in package and source order, each shown as the contract view shows it, without its documentation and with its name qualified, `module::name` or `module::Capability.operation`, indented by four spaces.

So the chain of wrappers reads both ways: a wrapper names its source, and the source names its wrappers. A name that names no capability of the program is reported as `bone show` reports a target that names nothing, `bone: no capability matches 'NAME'`, with the capabilities of that name as candidates, with status 1 and no entries. `--authority` takes none of the other options but `--diagnostic-format=human`, the default (status 2). Decided by the owner on 2026-12-25.

For a package `shop` with the listing of @capabilities ("A logical permission that carries data") as module `billing.approval`, a module `billing.invoices` whose `approve` takes a `borrow capability Approver`, an entry module `app` that takes an `Authority`, and the manifest lines `confine Authority to app, billing.approval` and `confine billing.approval::Approver to app, billing.invoices`:

```text
$ bone contracts --authority shop billing.approval::Approver
capability billing.approval::Approver
  declared in: billing.approval
  source: capability Authority
  data: limit: Int64
  boundary: bone.package:2: confine billing.approval::Approver to app, billing.invoices
  held in: app (1), billing.approval (4), billing.invoices (1)
  minted by:
    public function billing.approval::appoint(root: borrow capability Authority, limit: Int64) -> capability Approver
    authority { result derives_from root }
    effects { pure }
    ensures { result.limit == limit }
  narrowed by:
    function billing.approval::Approver.narrow(at_most: Int64) -> capability Approver
    authority { result derives_from Self }
    effects { pure }
    ensures { result.limit <= limit }
```

=== One declaration and what it depends on <contracts-selection>

`bone contracts <package> <target>…` shows only the declarations the targets name, written as for `bone show` (`module.path::name`, `stable:<token>` or `sem:1:<hex>`, @declaration-targets), together with the contracts of what they depend on, so that a reviewer or agent working on one function reads exactly the context it needs. A declaration depends on what its shown text, everything but its bodies, refers to by name:

- every type, record, enum, capability or trait declaration it names, in its signature, its contracts or, for a type, its definition;
- every function it calls there, which is to say a helper called in a `requires`, `ensures` or `fails` clause, or in a refinement predicate.

What is added this way brings its own dependencies, until nothing changes, and an implementation is shown when its trait and its target type both are. A function body is never shown and adds nothing: what a function calls is part of its implementation, not its contract. With `--calls`, what the targets' own bodies name and call is added too, one level deep: the contracts of the callees, with their dependencies, but not what the callees' bodies call. Their contracts are all a caller may rely on, so one level is the context needed to review or change a target; to follow a callee further, name it as a target. Without `--calls`, a function called only from a body is not shown.

The output has the format of the full view and its order: modules in package order, declarations in source order, whatever the order of the targets. `--targets`, `--evidence` and `--stats` work as above on the declarations shown; `--stats` still measures against the whole package's source. A target that names no declaration, or more than one, is reported as `bone show` reports it, with candidates, and the command exits with status 1 without printing a view. `--all` takes no targets and `--calls` needs one (status 2).

The same rule makes the default view: it starts from the public declarations instead of the targets, so it also shows a private helper that a public contract calls.

```text
$ bone contracts examples/expense_policy expense_policy.policy::decide
module expense_policy.domain

public record ExpenseClaim {
    amount_cents: Int64,
    category: Text,
    receipt: Bool,
    employee_active: Bool,
    domestic: Bool,
    submitted_days_ago: Int64,
}

public record ExpenseDecision {
    outcome: Text,
    reason: Text,
    reimbursable_cents: Int64,
}

module expense_policy.policy

public function decide(claim: ExpenseClaim) -> ExpenseDecision
effects { pure }
ensures { result.reimbursable_cents >= 0 }
```

Dependencies are found by name, as the rest of the view finds them: a name that several modules declare brings all of them, and a method is reached only through its trait or type.

=== Contracts that say nothing <empty-contracts>

`--stats` also names, on standard error, the public functions that `ensures nothing`, among the top-level functions the view shows (so `--all` adds the private ones that do), so that a reviewer can ask of each whether it should say something:

```text
contracts: ensures nothing: shop.orders::is_open, shop.orders::code
```

The conditions that say nothing are errors (@vacuity), and so is a narrowing that states nothing, so a package that checks has none to name. Decided by the owner on 2026-12-25.

Doc comments in the contract view are the package's documentation; there is no separate documentation generator.

== `bone diff` <bone-diff>

`bone diff [--source|--no-source] [--no-behavior] [--seed N] <old> <new>` compares two checked packages and reports, for each declaration matched by identity, whether it was added, removed or changed. An entry starts with a header line: `added`, `removed`, `changed` or `affected` (below), `public` for a public declaration (one not so marked is private), its kind and its `module::name`, and, for a changed one, what changed besides the facets below, in parentheses: `(body)`, `(documentation)`, `(body, documentation)` or `(comments)`. Under it comes one line per facet that differs: signature, attributes, effects added and removed, capability parameters added and removed, `requires` and `ensures` clauses added and removed, write set paths added and removed (`writes added: e.data`, `writes removed: e.texts`), type shape (fields, a capability's data fields among them, variants, representation, predicate), the interface a capability implements, added and removed, and the old name, kind or visibility, the header giving the new one (`name was: bank.account::take`). Contract changes are classified for callers:

#spec-table(
  (1.6fr, 1.6fr),
  ([Clauses changed], [Reported as]),
  (
    ([Only `requires` removed, `ensures` added or `writes` paths removed], [guarantees more / demands less (compatible for callers)]),
    ([Only `requires` added, `ensures` removed or `writes` paths added], [guarantees less / demands more (may break callers)]),
    ([Anything else, including a reworded clause], [changed (unknown)]),
  ),
)

A path replaced by a part of it (`e.failures` by `e.failures.pending`) writes less, and counts as a path removed; a path replaced by one that covers it counts as a path added. Decided by the owner on 2026-12-25. A version that declares no `writes` clause, when the other declares one, is compared by its inferred write set (@write-sets), the paths in its parameters of a record or tuple type. In either version an `inout` parameter of another type counts as named whole, since its mode covers it whether a `writes` clause names it or not (decided by the owner on 2026-12-25): so a first `writes` clause that states the inferred set changes no facet, and a declaration that differs only by it is not reported, while one that covers more adds paths and guarantees less. Decided by the owner on 2026-12-25. `writes nothing` is a `writes` clause with no path: it is compared as one, so replacing a clause's paths with it removes them, and a first `writes nothing` on a function whose body writes nothing that a path could name changes no facet. A declaration whose versions differ only in `writes` clauses that cover the same parts is not reported. Decided by the owner on 2026-12-25.

`ensures nothing` is an `ensures` clause with no condition: replacing it with a block adds the block's conditions, and replacing a block with it removes them. Adding or removing `ensures nothing` alone changes no condition and is reported as the facet line `ensures nothing added` or `ensures nothing removed`, which classifies nothing. Decided by the owner on 2026-12-25.

*Narrowings.* A function or operation that narrows or mints the same capability in both versions (@wrappers), and whose `ensures` or `requires` lost a clause or had one reworded (a clause the old version has and the new one does not, whatever the new one adds), gets a facet line after its `contract:` line, whatever that line says: `authority: narrowing guarantees less`, or `authority: minting guarantees less`; for an operation, after its name, `authority: narrow: narrowing guarantees less`. A `requires` removed demands less of callers, and lets the function give out more. The `authority:` line of the summary counts these declarations: `…; 1 narrowing guarantees less`. Decided by the owner on 2026-12-25.

*Boundaries.* The boundary lines of the two root manifests are compared too (@boundaries). A capability is _widened_ when some module or file of either version may hold it under the new lines and not under the old ones, and _narrowed_ when the reverse is true. Both are judged on the modules and files of both versions, so lines reordered, or rewritten with the same meaning, report nothing. When a capability is widened or narrowed, the report begins with an entry `changed manifest bone.package`: the lines only the new manifest has, each as `boundary added:` in canonical form (@bone-contracts), those only the old one has as `boundary removed:`, then a line `widened: C (modules)` or `narrowed: C (modules)` for each capability, in the order the lines name them, with the modules in byte order whose files changed. A capability may be both, in different modules. Decided by the owner on 2026-12-19.

*Holding.* Each declaration has a facet for the capabilities it holds (@boundaries): `holds added:` and `holds removed:` list the capabilities it holds only in the new version and only in the old one. A declaration whose name changed (`name was:`) and that holds capabilities lists them all as `holds:`, so that a reviewer sees authority move. An added declaration that holds capabilities lists them all as `holds:` too, those it holds in the new version, and a removed one those it held in the old version; the line follows the header line. Decided by the owner on 2026-12-20. A capability is named as the root's manifest would name it: bare for the prelude's, `module::Name` for the root's own, with the dependency's name as the first segment of the module for a direct dependency's, and for a package the root does not name, `module::Name` after the package's directory relative to the root and a colon (`../money:coin::Coins`). Decided by the owner on 2026-12-19.

*Minting and narrowing.* A function or operation that mints or narrows a capability in the new version (@wrappers), and did not do the same in the old one, an added one included, gets a facet line `authority: mints C from S` (`S` the capability it derives from, or `nothing`) or `authority: narrows C`; one that did and no longer does, a removed one included, `authority: no longer mints C from S` or `authority: no longer narrows C`. For an operation the line names it after the label, as other facets do: `authority: narrow: narrows approval::Approver`. A changed `authority` clause is a facet of its own, `derives from was: p` and `derives from now: q`. The summary's `authority:` line counts the declarations that mint or narrow and did not: `…; 1 minting added`. Capabilities are named as in *Holding*. Decided by the owner on 2026-12-25.

Error types and `fails` lines added and removed, compared as text, are reported as a facet of their own, `failure:`: a change that only removes them is `fails less (compatible for callers)`, one that only adds them is `fails more (may break callers)`, and any other is `changed (unknown)`. Guards are tried in order, so two more changes are `changed (unknown)`: the guards both versions have are in a different order (reported as `fails order: guards reordered`), or a guard was removed from before a guard that stays, which now takes the cases the removed guard took.

The facet lines say how a contract changed. They do not say whether the code honors it, and they say nothing about a change to a body. The rest of an entry is there for those two questions, in this order: the new version run against its own contract, the two versions run against each other, and, where neither settles the matter, the changed lines.

=== The contract on test and generated inputs

Every `requires`, `ensures` and `fails` clause and every refinement is checked as a program runs (Chapter 8), so running a function is a test of its contract. When any declaration differs, each changed or added top-level function, and each unchanged one that takes a type that may accept more values (below), is run in the new version on inputs that its `requires` admits: the calls the tests of the new version make to it, and up to 200 generated inputs. Each distinct input is run and counted once. The entry then says one of:

- `contract honored: on n generated inputs`: the function returned, or failed with an error its contract allows, on every one of them. When some of the inputs are calls the tests make, the line reads `on n inputs (t from the tests)`, here and in the lines below. When the function failed on some of them, the line goes on `, r of which returned`, as `behavior: same` does. A function without parameters is run once: `contract honored: when run (it takes no arguments)`. Decided by the owner on 2026-12-20.
- `contract broken: on b of n generated inputs`, with an input (`with:`) and what happened (`result:`). Broken means that the run stopped on a contract: the function's `ensures` or `fails` clause, a refinement, or the `requires` or `ensures` of something it calls, which is then named, as in `stopped: requires contract was not satisfied (in pay_for)`. When the comparison below shows an input on which the new version stops in the same way, the line gives no input of its own, and neither does a contract broken only as before the change (below).
- No line for a function that states no `ensures` and did not stop: nothing about its result was promised, so nothing is said to be honored. The summary counts it.
- `not run:` with the reason: those of `--evidence` (@evidence-status), as in `not run: no value of Load could be generated`, or `past the limit of 100 functions` (below). Decided by the owner on 2026-12-20.

Where the function also stopped on a defect that no contract describes, such as an overflow, the line says on how many inputs; for a function without `ensures` that is a line of its own, `stopped on a defect: on d of n generated inputs`, with an input and its `result:` when no comparison shows one.

An input shown is written after `with (from a test):` when a test of either version makes that call, so that a reader knows the package itself produces it; any other is an input the signature admits. An input or an outcome longer than 240 bytes is cut and ends in `...`. When the inputs of a function reach their common step limit (@diff-inputs), `(stopped at its step limit)` follows the count. Decided by the owner on 2026-12-20.

Where the old version has the same function with the same signature, each input the new version stops on is given to the old version too. What the old version also stopped on, in the same way, is reported as `as before the change`: it is a hole in the contract, usually a `requires` that admits values the body cannot handle, and not the work of the change under review, so no input is shown for it (`bone contracts --evidence` shows one). @diff-honored shows an unchanged function stopped by what it calls, the body that breaks its postcondition, and a function whose contract was already broken.

#listing([Contracts checked on generated inputs, in a package without tests (the entries of `bone diff --no-source`).], ```text
affected public function shop.prices::checkout
  contract broken: on 108 of 118 generated inputs
  behavior: differs on 108 of 118 generated inputs; 108 break a contract
    with: price = 10
    was: returned 10
    now: stopped: ensures contract was not satisfied (in discount)
changed public function shop.prices::discount (body)
  contract broken: on 115 of 125 generated inputs
  behavior: differs on 115 of 125 generated inputs; 115 break a contract
    with: price = 10
    was: returned 9
    now: stopped: ensures contract was not satisfied
changed public function shop.prices::ratio (body)
  contract broken: on 74 of 200 generated inputs, as before the change
  behavior: same on 200 generated inputs, 126 of which returned
```) <diff-honored>

=== Behavior on test and generated inputs

A contract can be honored by two bodies that do different things. So every top-level function that both versions have with the same signature, and that a change reaches (below), is also run in both versions on the same inputs, the calls the tests of the old version make to it and up to 200 generated inputs, and what each call did is compared: the value it returned together with what each `inout` argument holds afterward, the error it failed with, or the defect that stopped it.

A changed function gets a `behavior:` line: `differs on d of n generated inputs` with one input (`with:`) and what the old and the new version did with it (`was:` and `now:`; an input on which both returned, when there is one, and the shortest of those); `same on n generated inputs`, followed by how many of them returned when not all did, since a comparison in which nearly every call failed says little about the calls that succeed; or `not compared:` with the reason, left out when it is the reason the function was `not run`. Of two long outcomes that differ in a part, `was:` and `now:` show that part, with `...` for what both share before and after it. A function whose text is unchanged is listed, as `affected`, only when it was seen to behave differently, which happens when something it calls changed, or when the new version did not finish where the old one did (below), or when a type it takes may accept more values and its check finds a contract broken or a defect (below).

*What is not compared.* A function whose signature changed is `not compared: its signature changed`. The type of a parameter has changed when some value of the old type is not written the same in the new version: a field added, removed, renamed or of another type, a variant removed or changed, or the type renamed. A variant added, or another predicate, changes no old value, so such a function is still compared: an old input that the new predicate refuses counts as `refused` by the new version. Otherwise the line is `not compared: the types of its parameters changed (T)`, naming the innermost declared type that changed. A result whose type changed so would differ on every input, which says nothing of behavior: `not compared: the type of its result changed (T)`, and so for the type of an error, `not compared: the type of its error changed (E)`. A result or an error that holds a function or a capability has no text that says what it is: `not compared: its result holds a function` (or `a capability`). The check against the contract still runs. Decided by the owner on 2026-12-20.

*Calls that do not finish.* An input on which a version does not finish within the limits of a call (@diff-inputs) is no difference, breaks no contract and rejects no patch, but it is not left unsaid. After the counts comes `did not finish: on 12 more inputs` for inputs on which both versions, or the new version in its check, did not finish, and `did not finish: the new version on 3 inputs the old one finished on`, with the shortest of them (`with:`), for those on which only the new version did not finish. Such a function is not settled, and one whose text is the same is listed as `affected`. Decided by the owner on 2026-12-20.

*What is run.* A function whose text is the same in both versions, and from which no declaration is reached that is not the same, is the same code on the same inputs: it is counted as `same` without a run, for every input and not only those tried. A declaration reaches what it refers to: the functions it calls, in its body, its contracts and its lambdas, the functions it uses as values, the types it names with their predicates, and every implementation of a trait or an interface it calls through; the declarations of dependencies count. A declaration is the same when its text, without comments, is the same and each name in it refers to a declaration of the same name. At most 100 functions are run in one `bone diff`: the changed and added ones first, then the others by how many references away from a change they are, ties in the order of the report. A changed or added function past the limit has the line `not run: past the limit of 100 functions`, and the summary counts the functions past it (below). Decided by the owner on 2026-12-20.

*Types that accept more values.* A type _may accept more values_ in the new version when it is an enum with a variant added, a refined type whose predicate is written differently (its text, without comments) or removed, or a type that holds one: in a field, a variant's payload, the items of a list, the keys or values of a map, the elements of a tuple, or as the type a distinct or refined type is made from. A function whose text is the same in both versions and that takes such a type, directly or inside the types of its parameters, is checked against its contract in the new version, on inputs generated from the new types, as an added function is: the values only the new type accepts are inputs that the comparison, drawn from the old types, never gives it. It is not compared on those inputs, as the old version may refuse the new values. Unless its comparison shows a difference (above), such a function is listed, as `affected`, only when its check breaks a contract or stops on a defect other than as before the change; one whose check finds neither is counted in the summary and has no entry, as a settled function. These functions count toward the limit of 100, after the changed and added ones and before the others a change reaches. In `bone patch` a contract that such a check newly breaks rejects the patch, as any other. Decided by the owner on 2026-12-21.

Such a type is declared in a changed declaration, so the function reaches a change and is compared on the inputs of the old types as well (above); an input of its check that the old version cannot take is never `as before the change`. A narrowed predicate is written differently too, and the comparison shows the old inputs that the new type refuses. A distinct type that becomes refined accepts no more values. A type whose old values are not written the same in the new version has changed (_What is not compared_, above): a function that takes one is not compared, and this rule does not apply to it.

After `differs`, the line says what the contract makes of the difference. The differing inputs are counted by what the new version did: it broke a contract, it refused the input (its `requires`, or a refined type the input no longer satisfies), it stopped on a defect, or it did something its contract allows, as in `; 3 break a contract, 2 allowed by the contract`. When all of them are of the last kind the contract cannot see the difference: `; all allowed by the contract`, or, for a function without `ensures`, `; no ensures to tell them apart`. Such a difference is either wanted, or it shows what the contract should state and does not. @diff-behavior is a boundary that moved under a postcondition too weak to notice.

#listing([`bone diff` for a change to one body.], ```text
changed public function payroll.pay::overtime_minutes (body)
  contract honored: on 136 generated inputs
  behavior: differs on 1 of 136 generated inputs; allowed by the contract
    with: minutes = 2400
    was: returned 0
    now: returned 30
  (4 unchanged lines)
 requires { minutes >= 0 }
 ensures { result >= 0 }
 {
-    if minutes > threshold() {
+    if minutes >= threshold() {
         return minutes - threshold() + 30
     }
     return 0
 }
affected public function payroll.pay::overtime_pay
  stopped on a defect: on 1 of 200 generated inputs
  behavior: differs on 17 of 200 generated inputs; no ensures to tell them apart
    with: minutes = 2400, rate = 1
    was: returned 0
    now: returned 30
```) <diff-behavior>

=== Where inputs come from <diff-inputs>

`bone contracts --evidence`, `bone diff` and `bone patch` (@bone-patch) run functions on the inputs described here. The tests of the package, or of both versions, are run once, and the arguments of every call they make to a top-level function, directly or through other functions, are kept: up to 40 distinct calls of each function. These are inputs a person chose. The values inside them are kept too, by type, and serve the generator: for a type with an invariant that no value put together at random satisfies, the values the tests built are the well-formed ones there are. A test that fails or does not finish still shows the calls it made before that. Calls of generic functions and calls that pass a capability or a function are not kept, and neither is a call whose arguments are longer than 64 KiB as text, nor one after the 400th of a function in one test. Decided by the owner on 2026-12-20.

The other inputs are generated from the parameter types, up to 200 distinct ones that `requires` admits: in `bone diff` from those of the new version for the check of its contract, and of the old version for the comparison. When the parameter types show that there are no more than 200 combinations of values, as those of a function that takes an enum and a `Bool` do, each combination is an input. Decided by the owner on 2026-12-21. Otherwise:

- The first 40 are built from boundary values: an `Int64` is 0, 1, -1, the least or the greatest value, and a text, list or map is empty. A value of a refined type is also one at or next to each bound its predicate states: a comparison of `self` with an integer literal gives that integer and the integers one less and one more, and a comparison of `length(self)` gives texts, bytes, lists and maps of those lengths, when they are at most 4,096 characters or bytes, or 64 items or entries (limits decided by the owner on 2026-12-21). A comparison of a field, `self.f`, `self.f.value` or `length(self.f)`, to any depth, bounds that part of the value in the same way. Decided by the owner on 2026-12-20. Comparisons joined by `&&` and `||` are read; a predicate written another way, such as a call of a function, gives no bounds of its own. A refined value still satisfies its predicate, so of `refined Int64 where self >= 0 && self < 100` the boundary values tried are 0, 1 and 99. In the first of these inputs every part with a least bound is at it, and in the second every part with a greatest bound, so that a result that is largest when all are, such as a product, is tried; the other parts are 0 or empty in the first, and 1 or of length 1 in the second. In the third every part is 0 or empty, or as near to that as its bounds allow.
- The rest are drawn at random. Integers and texts are drawn from small values, from the literals written in the function, in the functions it calls and in both programs, each integer also one more and one less, and from values the input already holds. So the boundaries the code tests are likely to be tried, and the parts of an input are related: a key that is in the map, an id that one of the records has.
- A record, an enum value or a distinct value is built field by field, repeats one the input already holds, is one the tests built, or is the result of calling a function of the same program that returns the type. A value of a refined type always satisfies its predicate; when none can be built that does, one the tests built is used.
- An input that `requires` refuses is discarded: it is outside the contract. In the comparison that is the `requires` of the old version, and an input that only the new version refuses counts as a difference.

The input shown for a broken contract, a defect or a difference is shrunk before it is reported: integers move toward 0, texts, lists and maps lose characters or entries (the keys of a map are kept), an enum value becomes a variant with fewer fields, and a change is kept only when the input still satisfies its refinements and `requires` and still fails in the same way: the same contract (or the same defect) at the same place, or, in the comparison, a difference of the same kind (@diff-behavior). Shrinking stops after 500 runs. So `requires { x >= 0 } ensures { result < 1000 }` over the body `x * 2` is reported broken `with x = 500`, whatever input first showed it. The counts are of the inputs generated, not of those tried while shrinking.

The inputs of a function are drawn from its identity and a seed, so they are the same on every run and a report is repeatable. The seed is 0 unless `--seed N` gives another (`bone contracts --evidence`, `bone diff`, `bone patch`); another seed draws other random inputs, and the report names it, so that it can be run again. An input that was tried already is not tried or counted again, so a function over a small domain, such as one that takes an enum, is run on as many inputs as there are. After 800 generated inputs no more are generated, however few of them were new and admitted by `requires`. Decided by the owner on 2026-12-21.

*Limits.* A call may take 1,600,000 steps (@execution-limits), be 10,000 calls deep and use 64 MiB of memory; an input on which the function does not finish within them is discarded, and the report says how many there were (@evidence-status). A test whose calls are recorded may take 160,000,000 steps and use 256 MiB. The inputs of one function, with the calls that make values for them, may take 160,000,000 steps together, and after 40 inputs on which it did not finish no more are tried. Decided by the owner on 2026-12-20. In `bone diff` and `bone patch` the check of a function against its contract and its comparison have these limits each. All of these are counts, not times, so the report is the same on every machine.

Not run are a function that takes a capability or a function, one with a type parameter that has a trait bound (other type parameters are given `Int64`), one for which no input satisfied `requires`, and one for which no value of a parameter's type could be built. A function whose signature or parameter types changed is checked against its contract and not compared. Methods of implementations are not run, and a test is run only for the calls it makes: whether it passes is for `bone test` to say.

All of this is evidence, not proof. `honored` and `same` mean that no input tried showed otherwise; a contract broken, or a difference, only on inputs that neither the tests nor the generator reach is not found. `broken` and `differs` are facts about the input shown. `differs` says nothing about whether the difference is wanted; a change that adds a feature differs on purpose. `--no-behavior` leaves both the check and the comparison out. `bone patch` runs them on the patch it applies; `bone merge` does not run them.

=== Source

Source is what is left when the contract and the runs do not settle a change. A changed declaration whose implementation, documentation or comments changed ends in its changed lines, written as in a unified diff: a removed line starts with `-`, an added line with `+`, an unchanged one with a space, and up to three unchanged lines are kept on each side of a change, a longer unchanged run being replaced by its length, `(n unchanged lines)`. An added declaration ends in its whole source, every line marked `+`. Lines are compared within one declaration, in its formatted text, so moving a declaration or changing its neighbors shows nothing.

A function's changed body is settled when the two versions behaved the same on the inputs tried and no contract was broken that the old version did not break as well. Its changed lines are then left out, and if its documentation changed too, only the changed lines of the documentation are shown: documentation is read, not run. When, besides, the function broke no contract at all and nothing else about it changed (no facet line, no documentation), the entry itself is left out: the last line of the summary names it. So the report lists the functions that differ, that break a contract, whose contract, signature or effects changed, or that could not be checked, and a reviewer reads the source only of the first and the last. `--source` prints every entry and all its changed lines, `--no-source` no source lines; with `--no-behavior` there is no evidence to go by, every entry is listed and all changed lines are printed.

=== Summary

A summary ends the report, with a line for each facet callers depend on that changed: public API, effects, authority, contracts and failure (each as compatible, may break callers, unknown). The `authority:` line counts the capability parameters and the holds added and removed, the narrowings and mintings that guarantee less, and those added (@bone-diff). A line `boundaries:` follows it when the boundaries changed, naming each capability widened or narrowed and the modules: `boundaries: widened for Directory (web.upload); narrowed for Console (ui)`. Facets that did not change, and what the entries alone show, such as how many bodies, documentation comments or tests changed, get no line. Two lines are about the runs. `honored:` counts the changed, added and affected functions, and the unchanged ones checked because a type they take may accept more values, that honor their contracts on the inputs tried and, where there are any, those that break one, that break one only as before the change, that state no `ensures`, that stop on a defect, and that were not checked. `behavior:` counts the functions that differ, how many of those differ only where the contract is silent, and the functions that are the same and, where there are any, those that agreed on the inputs both finished on but finished on fewer in the new version (`1 finishes on fewer inputs`), that were not compared, and that were not run, past the limit of 100 functions (`214 not run`). `same behavior, contract kept, not listed:` names the changed functions whose entries were left out. When a test did not finish while its calls were recorded, in either version, a line says so: `recording the calls of 2 tests did not finish; calls they would have made are not among the inputs`. With `--seed N` other than 0, a last line `seed: N` names the seed the inputs were drawn from (@diff-inputs). Without the runs, with `--no-behavior`, the summary says `behavior: unknown (not analyzed)`. Two packages with the same declarations, those of their dependencies included, and the same boundaries give the one line `no declaration changes` and no summary. When the functions cannot be run at all, `bone diff` prints the reason and no report, and exits with status 1. Anything the tool cannot decide is reported as unknown, never as compatible.

== `bone show`

`bone show <package> <target>` prints one declaration's full source, body included, preceded by its target, identity and fingerprint. It is the "open the implementation" step, so its use can be counted.

== `bone patch` <bone-patch>

`bone patch [--dry-run] [--no-behavior] [--accept-broken] [--seed N] <package> <patch-file|->` applies a patch: a plain-text list of operations addressed to declarations. New declarations are literal source between `<<<` and `>>>` lines, not escaped.

```text
bone-patch 1

replace <target>
base fp:<16 hex digits>
<<<
<the new declaration, literally>
>>>

add <module.path>
in <file relative to the package>          (optional)
after <target>                             (optional)
<<<
<one or more declarations>
>>>

remove <target>
base fp:<16 hex digits>
```

Applying a patch verifies every base fingerprint, splices the operations into the files by declaration span, formats the changed files, and checks the whole patched package. Files are written only if everything succeeds; otherwise nothing is written. The report lists each operation with its old and new fingerprints, the files written, and the contract delta of the change in the format of `bone diff --no-source`: the facet lines, then for each function the patch replaces or adds whether it honors its contract (`contract honored` or `contract broken`, with an input) and, for a replaced one, whether it behaves as before; an unchanged function that behaves differently because of what it calls, or whose check finds a contract broken on values that a type it takes newly accepts, is listed as `affected`, and a replaced function that kept its contract and behaved as before is named in the summary only. Source lines are never printed: the patch holds the new text. `--no-behavior` leaves the runs out, giving the report of `bone diff --no-source --no-behavior`. A patch that newly breaks a contract is rejected: a function it replaces, adds or affects stops on a contract on an input on which the old version did not stop in the same way. The report is printed in full, with the input, followed by `bone: patch rejected: it breaks the contract of <function> (--accept-broken writes it anyway); nothing was written`. A contract the old version already broke on the same inputs (`as before the change`) does not reject the patch, nor do a difference in behavior, a defect or a function that was not run; those are only reported. `--accept-broken` writes the patch anyway. With `--no-behavior` nothing is run, so nothing is rejected for a contract. `--dry-run` reports, and rejects, the same without writing. The functions run, their inputs and their limits are those of `bone diff` with the package before the patch as the old version and the patched package as the new (@diff-inputs): at most 100 functions in one patch, so a function past the limit is not run and does not reject it, and the summary counts it. Decided by the owner on 2026-12-20. A stale fingerprint, an unknown target, a patched package that does not check or a newly broken contract rejects the patch (exit status 1); a malformed patch exits with 2. Two patches that touch different declarations do not conflict; a real conflict shows up as a stale fingerprint or a failed check. A patch addresses declarations only, so it cannot change the manifest, and a patched package that breaks a boundary (@boundaries) does not check and is rejected like any other.

== `bone merge` and `bone merge-file`

`bone merge [--dry-run] <base> <ours> <theirs> -o <directory>` merges two changes to a package by declaration. Declarations are matched by identity: a declaration changed on one side is taken from that side, identical changes merge, additions and removals carry over, and a declaration changed differently on both sides, or removed on one side and changed on the other, or added on both sides with different text, is a conflict. `use` lines are merged as a set of imported names per file. The merged package is formatted and checked; if it does not check, that is a _semantic conflict_, reported with the declaration each error is in and the side that last changed it. Conflicts are reported in program terms, with each side's contract delta; nothing is written unless the merge is clean.

Under a declaration that a side of a conflict added or removed, the report has the line `holds:` with every capability the declaration holds, as `bone diff` prints it for one that is only in the new or only in the old version: for one added, what it holds in that side; for one removed, what it held in base. A declaration that holds none has no such line. Decided by the owner on 2026-12-21.

The merged package is checked with ours' manifest, so a declaration that breaks one of its boundaries (@boundaries) is a semantic conflict like the others. The manifest is not merged (@packages), so changes to the boundaries are reported instead: when the boundary lines of ours or of theirs widen or narrow a capability relative to base's, judged as `bone diff` judges them on the modules and files of all three versions, the merge reports it, and when theirs changed the boundaries and ours' do not mean the same as theirs', that is a conflict, since theirs' change would be lost. `bone merge-file` cannot see manifests; the check after a git merge enforces them. Decided by the owner on 2026-12-19.

`bone merge-file <base> <ours> <theirs> [<path>]` is the same merge for one file, parse-only, for use as a git merge driver (`*.bone merge=bone` in `.gitattributes`). Conflicting declarations appear whole between conflict markers. Because it cannot see other files, a package must be checked after every git merge. `docs/merging.md` gives the complete rules.

== Inspection and diagnostics <inspection>

`bone inspect` prints what the compiler found out about a program that checks, as one JSON object: its files, those of its dependencies included; its declarations and lambdas, with the effect row of each function, lambda, test, capability operation and method, declared or inferred; its locals, with their types; every reference, with what it refers to; and the type of every expression, written as source writes types. The prelude's own are left out. A place is a file and byte offsets into it. For a program that does not check, it prints the diagnostics as JSON, as `bone check --diagnostic-format=json` does. It is a debugging aid, not an interface: its shape follows the compiler and may change in any version.

Diagnostics have a stable code, a severity, a message and source locations, in human form or as JSON with `--diagnostic-format=json` (@diagnostics).

== Limits

- `bone patch` rejects a newly broken contract only when one of the inputs it tries shows it, and `bone merge` does not run the merged code.
- Contract clauses are compared as text, so an equivalent rewording is reported as changed (unknown).
- Private declarations cannot carry `@stable`, so renaming one is a removal plus an addition. Members and locals have no identity and are matched by name.
- Two different changes to the same declaration conflict, even when they touch different parts of its body.
- Declaration order within a file and comments outside declarations follow fixed rules rather than being merged.
- Planned after these are in use: structured patch operations that need no new body (rename, add or remove a contract clause, change an effect row). Edits anchored inside a function body are not planned; replacing the declaration covers them.

#status-table((
  ([`bone contracts` with `--all`, `--stats`, `--targets`, `--evidence`, `--seed`], [Implemented]),
  ([One declaration and its dependencies: `bone contracts <package> <target>…`, `--calls`], [Implemented]),
  ([`bone diff`, `bone show`, `bone patch`, `bone merge`, `bone merge-file`], [Implemented]),
  ([Contract check and behavior comparison in `bone diff`], [Implemented]),
  ([Contract check and behavior comparison in `bone patch`; rejecting a patch that newly breaks a contract], [Implemented]),
  ([Contract check and behavior comparison in `bone merge`; running methods of implementations], [Planned]),
  ([`bone inspect` as an unversioned debugging aid], [Implemented]),
  ([Diagnostic codes, human and JSON output], [Implemented]),
  ([Boundaries in `bone contracts`, `bone diff`, `bone patch` and `bone merge`], [Implemented]),
  ([Narrowings and mintings in `bone check` (`BONE-CONTRACT-010`) and `bone diff`], [Implemented]),
  ([`bone contracts --authority`; minting and narrowing in `bone diff`], [Implemented]),
  ([Inferred write sets in `bone contracts` (`// writes { … }`) and in `bone diff`], [Implemented]),
))

= Later <later>

These are neither designed nor planned for now. Each line says what the item is and what it waits on. Nothing here constrains the current language.

#spec-table(
  (1.3fr, 2.4fr),
  ([Item], [What it is, and what it waits on]),
  (
    ([Native back ends for ARM and x86], [Compiling to machine code without a Wasm runtime. Left open deliberately; no route is chosen. LLVM is ruled out as a dependency. Until then native execution is available by compiling a built module ahead of time with a Wasm engine. A second back end is also the point at which a shared lowered form between the typed IR and the emitters becomes worth having. Waits on a real need that Wasm does not meet.]),
    ([Text interpolation], [Embedding values in text literals. Text operations exist (@text); waits on a design. `{` stays an ordinary character, and an escape such as `\(` is free for it; raw text literals never interpolate.]),
    ([Sets and other library algorithms], [A set type and similar functions. They can be written in Bone over `List` and `Map`, as `map`, `filter`, `fold` and `sort_by` are (@prelude); waits on demand from real programs.]),
    ([`Float64`], [One floating-point type with defined NaN behavior. Waits on a real program that needs it.]),
    ([Decimal numbers], [Fixed-scale decimals for money and measurements. Waits on a real program that needs them.]),
    ([Graphemes], [User-perceived characters. Code points exist (@text); waits on a program that needs them.]),
    ([Record invariants], [A predicate over a record's fields, checked at construction, like a refined type. `.value` and refined `fails` exist; waits on a design for construction and field assignment.]),
    ([Effect aliases], [One name for a group of effects. Waits on signatures becoming long in real programs.]),
    ([Package capability policy], [Allowing or denying effects per dependency. Boundaries confine capabilities to modules and directories, dependencies included (@boundaries); waits on programs that depend on code their authors do not control.]),
    ([Wrappers of several sources], [A capability built from several capabilities, for code that needs them together, such as a loader that resolves and reads. Waits on a program the host's narrowing does not serve.]),
    ([Static proof], [Proving contracts for all executions instead of checking them in each. Waits on the contract surface settling; no prover is planned.]),
    ([Structured concurrency], [Concurrent child tasks with a bounded lifetime, and suspension as an effect. Waits on a WebAssembly host that needs asynchrony.]),
    ([Dependency-qualified identities], [Declaration identities that span forks and vendored copies. A dependency's identities are qualified by its directory relative to the root (@identity); waits on a package registry.]),
    ([Versioned data schemas], [Records with wire-format versions and migrations. Files are a host boundary that persists data (@host-files); waits on programs whose stored data outlives a change of its types.]),
    ([Package registry], [Publishing, signing and fetching packages. Path dependencies exist (@packages); waits on packages shared beyond one repository.]),
    ([Reproducible builds], [Bit-identical outputs from identical inputs, stated as a guarantee. Waits on a release process that needs it.]),
    ([WebAssembly Component Model], [Interfaces and worlds as the host boundary. The module interface is stable (version 3, @wasm); waits on a host that needs the Component Model.]),
    ([Incremental compilation], [Recompiling only what changed. Waits on compile times that need it.]),
    ([Validated deserialization], [Reading external data into typed values. Refined types that fail with an error exist (@refined), and files deliver texts and bytes (@host-files); waits on a design for parsing them into typed values.]),
    ([Diagnostic repairs], [Machine-applicable repair candidates in diagnostics. Waits on stable diagnostic subjects.]),
    ([Approval policies], [Checks that flag new capabilities or weakened contracts in a change. Waits on use of `bone diff` in review.]),
    ([`bone new`, `bone explain`], [Project scaffolding; explanations of diagnostic codes. Waits on use of `bone.package` manifests; on a stable code catalog.]),
    ([Language server], [Editor support. Waits on the language settling.]),
    ([Time and randomness], [Clock and entropy capabilities in the host profile. A program can declare a `Clock` interface and implement it in Bone (@interfaces); waits on a program that needs the host's clock or entropy.]),
    ([Networking], [Network capabilities. Waits on structured concurrency.]),
    ([List patterns], [`[]`, `[x]`, `[first, ..rest]` in `match`. Indexing, `get` and `let … else` cover fixed positions, and a `..rest` binding would copy the rest of the list at every match; waits on a program that is clearly shorter with them and a list view that does not copy.]),
  ),
)

#set heading(numbering: (..nums) => if nums.pos().len() == 1 { "Appendix " + numbering("A.", ..nums) } else { numbering("A.1", ..nums) })
#counter(heading).update(0)

= Grammar <grammar>

The grammar of the language described here, as implemented. Terminals are in quotes; `NAME` is an identifier, `TEXT` a text literal, `INTEGER` an integer literal, `NL` a newline. Where a rule writes `","` between items, only a comma separates them. The statements of a block are separated by newlines; the entries of an effect row, contract conditions, `fails` lines, invariant conditions and `match` and `recover` arms, written below without separators, by a newline or a comma.

```text
file            := "module" path NL use* declaration*
use             := "use" path NL
                 | "use" path "." "{" NAME ("," NAME)* ","? "}" NL
path            := NAME ("." NAME)*

declaration     := annotation* visibility? (record | enum | type_decl | trait
                   | implementation | capability | function | test)
annotation      := "@entry" | "@stable" "(" TEXT ")"
                 | "@intrinsic" "(" TEXT ")"                (prelude only)
visibility      := "public" | "private"

record          := "record" NAME type_params? "{" field_list? "}"
field_list      := field ("," field)* ","?
field           := NAME ":" type
enum            := "enum" NAME type_params? "{" (variant ("," variant)* ","?)? "}"
variant         := NAME ("(" field_list? ")")?
type_decl       := "type" NAME type_params? "="
                   ("distinct" type
                   | "refined" type "where" expression ("fails" expression)?)
                 | "type" NAME type_params?                 (intrinsic only)
type_params     := "<" NAME ("," NAME)* ","? ">"

trait           := "trait" NAME "{" (member effects contract*)* "}"
implementation  := "implementation" NAME "for" type
                   "{" (member effects contract* measure? block)* "}"
capability      := "capability" NAME (":" NAME)? ("from" NAME ":" "capability" NAME)?
                   "{" field_list? (member authority? effects contract* (measure? block)?)* "}"
                                         (all operations have a block, or none)

function        := signature authority? effects? writes? contract* measure? block
                 | signature effects contract*              (intrinsic only)
measure         := "decreases" "{" expression "}"
signature       := "function" NAME fn_params? "(" param_list? ")" "->" type
member          := "function" NAME "(" param_list? ")" "->" type
fn_params       := "<" fn_param ("," fn_param)* ","? ">"
fn_param        := NAME (":" NAME)? | "effects" NAME
param_list      := param ("," param)* ","?
param           := NAME ":" mode? type
mode            := "borrow" | "inout"
authority       := "authority" "{" "result" "derives_from" (NAME | "Self") "}"
effects         := "effects" "{" effect* "}"
effect          := "pure" | "panic" | "diverge" | NAME
                 | "fails" "<" type ">"
                 | path "<" (NAME | "Self") ">"
writes          := "writes" ("{" write_path (("," | NL) write_path)* "}" | "nothing")
write_path      := NAME ("." (NAME | INTEGER))*
contract        := "requires" "{" condition+ "}"
                 | "ensures" ("{" condition+ "}" | "nothing")
                 | "fails" "{" fails_line+ "}"
fails_line      := expression "when" expression | pattern
condition       := expression
test            := "test" TEXT ("(" NAME ":" "capability" NAME ")")? expression

type            := NAME type_args? | "(" ")" | "(" type ("," type)+ ","? ")"
                 | "capability" NAME
                 | "function" "(" (type ("," type)* ","?)? ")" "->" type
                   ("effects" "{" effect* "}" | "effects" NAME)
type_args       := "<" type ("," type)* ","? ">"

block           := "{" statement* expression? "}"
statement       := "let" let_pattern (":" type)? "=" expression ("else" block)?
                 | "var" NAME (":" type)? "=" expression
                 | place assign_op expression
                 | "return" expression?
                 | if_expr
                 | "while" expression loop_spec block
                 | "loop" loop_spec block
                 | "for" binder "in" source block
                 | "break" | "continue"
                 | "panic" expression
                 | "require" expression "else" block
                 | "unreachable"
                 | "fail" expression
                 | expression
if_expr         := "if" expression block ("else" (block | if_expr))?
assign_op       := "=" | "+=" | "-=" | "*=" | "/=" | "%="
place           := NAME ("." (NAME | INTEGER) | "[" expression "]")*
loop_spec       := ("invariant" "{" condition* "}")? ("decreases" "{" expression "}")?
let_pattern     := NAME | pattern                 (a bare NAME is the binding)
binder          := name_or_ | "(" pattern ("," pattern)+ ","? ")"
                 | NAME "(" (pattern ("," pattern)* ","?)? ")"
name_or_        := NAME | "_"
source          := expression (".." expression)?

expression      := literal | NAME | path | block | "(" expression ")"
                 | "(" expression ("," expression)+ ","? ")"
                 | if_expr
                 | "match" expression "{" arm* "}"
                 | expression "." (NAME | INTEGER)
                 | expression "[" expression "]"
                 | expression type_args? "(" (argument ("," argument)* ","?)? ")"
                 | "[" (expression ("," expression)* ","?)? "]"
                 | "[" ":" "]" | "[" entry ("," entry)* ","? "]"
                 | quantifier
                 | NAME type_args? "{" (field_value ("," field_value)* ","?)? "}"
                 | expression "with" "{" field_value ("," field_value)* ","? "}"
                 | unary_op expression | expression binary_op expression
                 | expression "is" pattern
                 | "old" "(" expression ")" | "result" | "Self"
                 | "try" (call | update) ("recover" "{" recover_arm+ "}")?
                 | "inout" method_call | lambda
lambda          := "function" "(" param_list? ")" "->" type effects? block
call            := expression type_args? "(" (argument ("," argument)* ","?)? ")"
                 | "inout" method_call | "(" call ")"
update          := expression "with" "{" field_value ("," field_value)* ","? "}"
                 | "(" update ")"
method_call     := expression "." NAME type_args? "(" (argument ("," argument)* ","?)? ")"
argument        := (NAME "=")? "inout"? expression
entry           := expression ":" expression
field_value     := NAME ("=" expression)?
quantifier      := ("all" | "any" | "count" | "sum") binder "in" source block
arm             := pattern ("if" expression)? "=>" expression
recover_arm     := (pattern | NAME ":" type | "(" ")") ("if" expression)? "=>" expression
pattern         := alternative ("|" alternative)*
alternative     := "_" | "true" | "false" | "-"? INTEGER | TEXT | NAME
                 | "-"? INTEGER ".." "-"? INTEGER
                 | NAME "(" (pattern ("," pattern)* ","?)? ")"
                 | "(" pattern ("," pattern)+ ","? ")"
                 | NAME "{" (field_pattern ("," field_pattern)* ","?)? "}"
field_pattern   := NAME ("=" pattern)?
literal         := INTEGER | TEXT | "true" | "false" | "(" ")"
unary_op        := "!" | "-"
binary_op       := "||" | "&&" | "==" | "!=" | "<" | "<=" | ">" | ">="
                 | "+" | "-" | "*" | "/" | "%"
```

Notes. A public function declares `effects`; a private function may leave it out and has its row inferred (@rows). Trait methods, implementation methods and capability operations always declare it. Notes. Clauses appear in the order `authority`, `effects`, `writes`, `requires`, `ensures`, `fails`, each at most once; `writes` only on a top-level function; capability operations and the method declarations of a trait may carry `requires`, `ensures` and `fails`, a capability operation with a body also `decreases`, and an implementation method `ensures`, `fails` and `decreases` but not `requires`. `try` binds to the call or update alone, the outermost operation of its operand, so `try f(x) == 5` compares the call's result and `try load(id) with { x = 1 }` covers the update but not `load(id)`. The patterns of a `recover` arm or a `fails` line may also be a bare type name. A `fails` line is a `pattern` when it has that shape and no `when`, and otherwise a guard; in a guard the first expression is the error. In a `recover` arm, `NAME ":" type` binds a whole value of that type and `"(" ")"` names the unit type; either, or a bare type name, is the success arm when the type is the call's result type (Chapter 7). `result` is valid only in `ensures`, and `Self` as a value only in the body and contracts of an operation with a body, and `old` only in `ensures`. `in`, `all`, `any`, `count` and `sum` are contextual words: they are read as written above only in the header of a `for` loop or a quantifier and are otherwise identifiers. `nothing` is a contextual word: it is read as written above only directly after `ensures` or `writes`. `writes` is read as a clause only after a signature; elsewhere it is an identifier. `..` is valid only in a `source`, where it binds more loosely than every other operator, and between the literals of a range pattern. The `(` of a call, the `[` of an index, the `{` of a record literal, and the `(` and `{` after the name in a pattern are on the line of what they follow; a `(`, `[` or `{` that begins a line never continues what is before it. `@intrinsic`, a `type` without `=` and a function without a body are accepted only in the prelude. `with` is postfix, like `.` and a call. In an expression, `<…>` is read as type arguments only directly after a name or field and only when it closes before `(`, `.` or `{`; otherwise `<` is a comparison. A payloadless variant inside another pattern is written `name()`. A `|` that begins a line continues the pattern before it. In a `for` or quantifier header, and after `is` there, `..` after an integer literal belongs to the pattern. In a pattern, `"-" INTEGER` is one negative literal, not an operation. In the value of a `match` or `recover` arm, a `-` that begins a line outside any bracket opened in that value ends the value and begins the next arm. The pattern after `is` binds names only as a conjunct (@patterns), and `is` does not chain with another comparison. The expression after `return` begins on the same line. As an expression, `if` requires `else`. A zero-arm `match` is valid only on an enum with no variants. A test's expression is usually a block. `function` followed by `(` in an expression begins a lambda, and `result` and `old` are not valid inside one (@lambdas).

= Not part of Bone <not-part>

These features are familiar from other languages or have been proposed for Bone, and are deliberately left out. Each group gives the reason. Re-adding one needs a new decision, not a pull request.

#spec-table(
  (1.5fr, 2.2fr),
  ([Left out], [Why]),
  (
    ([Affine-by-default values, moves of data, partial moves, deterministic destruction and observable cleanup order, the `Copy` trait, owned and reference-counted parameter modes, resource handles], [Aggregates are immutable values owned by the runtime; a copy is as safe as a move, destruction is unobservable, and copyability is structural. Only capabilities, and the bound operations that carry their authority, need tracking.]),
    ([Lifetime and region parameters, inferred borrow regions, borrowed views and slices, interior-mutability cells, `Send`/`Share`], [There are no reference values to relate, alias or share; immutable values are always safe to share.]),
    ([Lexical regions and arenas, allocator capabilities, address pinning, `Drop` and `close`, scoped `using` bindings], [Memory belongs to the runtime, and host resources are capabilities; there is nothing for a program to release.]),
    ([`unsafe` blocks and effects, raw pointers, unchecked refinement (`assume_refined`), C FFI and `extern` declarations], [WebAssembly memory is sandboxed and the host import is the only trust boundary; an unchecked refinement would make every refinement untrustworthy.]),
    ([A dependency on LLVM; a Bone VM; runtime profiles (embedded, real-time); `@repr` and a stable native ABI], [WebAssembly is the first target. Native code is left open (see Later), but not through LLVM, and nothing in the language depends on a native layout or ABI.]),
    ([Real-time and heap-free profiles, `resources { … }` clauses, cost contracts], [Embedded is not a target, every aggregate allocates, and such claims can be neither met nor checked at run time.]),
    ([Ghost state, lemmas, proof terms, proof modes, solver configuration and proof caches, dependent typing, symbolic execution and model checking as discharge methods, separation logic and atomicity verification, static discharge of refinements], [No prover is planned. Contracts are checked at run time; proof is listed under Later only as a possibility.]),
    ([Integer types other than `Int64`, pointer-sized integers, `BigInt`; units of measure and currency in types; fixed arrays `Array<T, N>`; growable `Vector<T>`; `Stream<T, E>`; lazy and streaming sequence kinds], [No pointers and one 64-bit slot per value; distinct types and a library `Money` give domain safety; the `List` value covers sequences with one eager model, and appending to it in a `var` is already amortized constant time.]),
    ([Associated types, constants and effects; trait objects (`dynamic Trait`); multiple bounds, variance, higher-kinded and const parameters; extension methods; overloading], [None makes a contract shorter or stronger; monomorphization and function values cover dynamic dispatch; one name, one declaration keeps identity and lookup trivial. The prelude's `length` and `get` are the one exception, chosen by the type of the first argument, and no program can declare another (@prelude).]),
    ([General algebraic handlers and resumptions; exact capability-backed handlers (removed)], [The stated use, substituting behavior in tests, is served by passing a different capability that implements the same interface (@interfaces).]),
    ([Inline refinements on parameters and fields; refinement by named predicate (`using`); frame clauses (`preserves`); a separate `spec` block for examples and properties], [`requires` states facts about a call and refined types facts about a type; under value semantics the frame is the `inout` parameters and the effect row; tests plus contract-driven generation replace `spec` blocks.]),
    ([Refined, protocol-state and reference patterns], [They need a prover, linear resources, or references.]),
    ([Actors, mailboxes, channels, supervision, race-safety analysis, lock ordering, protocol typestate, transactions, commit-coupled outbox events (`emit`), durable workflows and sagas, timeouts, cancellation and retry], [No shared mutable state and no threads; call-order rules are an enum state plus `requires`; transactions and workflows belong to capabilities and frameworks, not the language.]),
    ([Mandatory declaration ordering; editions and the `edition` line], [Identity makes order irrelevant and sorting churns diffs; without an ecosystem an edition is only an extra version axis.]),
    ([`open enum` and fallback arms], [Matters only across separately versioned packages and wire schemas, neither of which exist. Every enum is closed.]),
    ([`region` blocks], [An ordinary block scopes names; there is no memory for a region to own.]),
    ([`modify` blocks; uninitialized `var` and definite-initialization analysis], [A `var` and an `inout` parameter are the places that change; an `if` or `match` expression initializes a `var` that depends on a condition.]),
    ([`function Type.name(self: Type, …)` declarations], [A function name is one identifier; trait methods are the only dot calls.]),
    ([A dot call on an ordinary function (`x.f(y)` for `f(x, y)`)], [Two spellings of one call, and a lookup rule that depends on the first argument's type, add review surface without making any contract shorter.]),
    ([Bound operations and lambdas that carry authority in record and enum fields (not in this version)], [A field's type cannot name the local the authority came from, so the checker would lose it; such a value stays in locals, tuples, callbacks and results that say what they derive from.]),
    ([Named arguments out of declaration order], [The written order must be the evaluation order.]),
    ([`unreachable because { … }`], [A predicate that is neither evaluated nor proved is an untrustworthy claim; plain `unreachable` says the same without one.]),
    ([Module, package and friend visibility levels; wildcard, relative and aliased imports, re-exports; capability-gated internal access], [Public and private suffice; visibility is not authority.]),
    ([Procedural and typed derives, semantic transforms, build scripts, runtime reflection], [Structural equality and copying cover what derives usually produce; reflection weakens what a signature promises.]),
    ([Intent blocks; a semantic-patch language with prose `preserve` clauses; change-evidence envelopes and attestations; a full serialized semantic IR as a public artifact; `bone check-change`, `bone verify`, `bone audit`, native build targets], [Prose fields are unchecked claims; `bone contracts`, `bone diff` and `bone patch` are the compact projections the purpose needs; process infrastructure is not language.]),
    ([A built-in `Result` type with `ok` and `err`, a compiler-known `Option` with `some` and `none`, the `?` operator, `success =>` and `failure =>` postconditions (all removed)], [Failure is an effect declared in the row, with every early exit marked by `try`, and stated by a `fails` block; absence is the ordinary prelude enum `Option` (Chapter 7).]),
    ([Panic policies (abort, restart, terminate task)], [One behavior: report and stop.]),
    ([Contract-ignoring execution policies], ["Runtime-checked" must always mean checked.]),
    ([An `Arguments` capability with `count` and `get`; entry points restricted to one or two `Int64` values passed with a dedicated flag (both removed)], [The entry point's parameters are the program's inputs, of any data type, and a final `List<Text>` takes raw arguments; a second mechanism for the same input, or a type that is special at the entry, only adds rules.]),
    ([`bone effects`; versioned `bone inspect` schemas], [A declared effect row is part of the signature `bone contracts` shows; `bone inspect` is a debugging aid whose shape follows the compiler, not an interface.]),
  ),
)

== Removed forms <removed-forms>

These forms were accepted by earlier compilers and are now errors. Nothing is scheduled for removal at present.

#spec-table(
  (1.4fr, 2.2fr),
  ([Removed], [Replaced by]),
  (
    ([`handle effect<c> with provider { … }`], [Passing a different capability that implements the same interface (@interfaces). `handle` is an ordinary identifier again; `with` stays reserved for record update.]),
    ([`capability W derives_from source: capability S { … }`], [`capability W from source: capability S { … }`, optionally implementing an interface: `capability W: I from source: capability S { … }`.]),
  ),
)

= Changes since v0.1 <changes-since-v0-1>

Each line below names one change to the language or its tools since version 0.1 of this specification that a program written for v0.1 may have to follow, and links to the section that describes it.

- A capability literal is allowed only in the module that declares the capability (`BONE-AUTHORITY-002`); a program that built one elsewhere calls a function of the declaring module (@capabilities).
- A function that returns a capability without an `authority` clause returns one that derives from nothing (`BONE-AUTHORITY-001`); a program that returned a capability with sources that way declares `authority { result derives_from p }` (@wrappers).
- The prelude declares `Authority`, which an entry point and a test may take (@capabilities).
- An operation that returns a capability without `derives_from Self` returns one that derives from nothing (`BONE-AUTHORITY-001`); a program whose operation returned a capability derived from its wrapper's source that way declares `authority { result derives_from Self }` (@wrappers).
- An effect-row parameter may not occur in the type of an `inout` parameter (`BONE-EFFECT-008`); a program that passed a callback `inout` to a function with `<effects E>` returns it instead (@callbacks).
- A bound operation given for a function type whose row is not an effect-row parameter is `BONE-EFFECT-007`, even when its row is `pure`; a program that passed one declares the parameter with `<effects E>` (@callbacks).
- A wrapper's source is used in its operations as `Self` is: moving or returning it is `BONE-OWNERSHIP-006` (@capabilities).
- A public function that returns a value or has an `inout` parameter, other than the entry point, states `ensures`, or `ensures nothing` (`BONE-CONTRACT-008`); an empty `requires` or `ensures` block is `BONE-PARSE-017` (@preconditions).
- A condition that says nothing, and a narrowing or minting that states nothing, is an error (`BONE-CONTRACT-009`, `-010`); `bone contracts --stats` no longer names them (@vacuity).
- A public function with an `inout` parameter of a record or tuple type declares its write set, `writes { … }` or `writes nothing` (`BONE-CONTRACT-011`, `-012`); an empty `writes` block is `BONE-PARSE-017`; `writes` and `nothing` are contextual words (@write-sets).
- `--evidence` runs a function that `ensures nothing`, and says `(it ensures nothing)` (@evidence-status).

= Changes since the Sol specification v0.3 (December 13, 2026) <changes>

This document is version 0.1 of the specification of Bone. Earlier documents were numbered separately from the language; from v0.1 on, the specification's version is the language's version. The previous document was the Sol specification v0.3 of December 13, 2026: the language was called Sol until December 14, 2026. Each line below names one change to the language or its tools since that document and links to the section that describes it.

== Added

- Capability interfaces: a capability that has no source, implements no interface and whose operations have no bodies is an interface, `capability X: I { … }` implements it in Bone, and calls through it dispatch at run time (@interfaces).
- Capability wrappers built `from` one source capability, with or without an interface (@wrappers).
- Record update `p with { field = value }`, also on distinct and refined types over a record (@record-update).
- `try` on a record update of a refined type that names an error (@record-update).
- The variant test `e is pattern` (@patterns).
- Grouped imports, `use a.b.{C, D}`, sorted by `bone fmt` (@imports).
- `Int64` and `Text` literal patterns (@patterns).
- Hexadecimal integer literals, `0x7f` (@lexical).
- The escapes `\'` and `\u{h}` in text literals and program arguments (@lexical).
- Character literals, `'a'`, which are `Int64` code points (@lexical).
- Closed range patterns, `'a' ..= 'z'` (@patterns).
- Raw text literals, `R"(…)"` and `R"delim(…)delim"`, which may span lines (@lexical).
- The `inout` marker at the call site, `f(inout x)`, and before a method call whose receiver is `inout`, `inout counter.bump()` (@parameter-modes).
- Text operations: `+`, `+=`, ordering, `length`, `to_text`, `to_int` (@text).
- Byte offsets in texts, `byte_length`, `is_boundary`, `slice`, `find`, `find_from`, `matches_at`, `contains`, `starts_with`, `ends_with`, `split`, `join`, `trim`, `replace`, `next_boundary`, `to_text_base` and `to_int_base` (@text).
- A violated `requires` of a prelude function is reported at the program's call (@text).
- `Bytes`: bytes literals, indexing, `length`, `get`, `+`, `+=`, `slice`, `find`, `find_from`, `to_bytes`, `to_text`, equality, ordering and program arguments (@bytes).
- Code points of a text: `code_point_at`, `code_points` and `code_point_text` (@text).
- `List<T>` and `Map<K, V>`, collection literals, indexing and index places (@lists, @maps, @literals).
- `for` loops over lists, maps and ranges (@for).
- Quantifiers `all`, `any`, `count` and `sum`, in contracts and in code (@quantifiers).
- `.value` on distinct and refined values (@distinct).
- Refined types that name an error, `fails E`, and construction with `try` (@refined).
- Whole-error bindings, `name: Type`, and the success arm in `recover` (@recover).
- Contracts on implementation methods and on capability operations with a body, including `decreases` (@abstraction-contracts).
- Contracts on trait method declarations and on interface operations, binding every implementation (@abstraction-contracts).
- Measures for recursion: `decreases` on functions, required on a cycle of calls unless the function declares `diverge` or recurses on parts of a parameter, and checked at run time (@recursion).
- Interface dispatch and calls on a wrapper's source in the recursion check (@recursion).
- A prelude written in Bone, with `@intrinsic` declarations (@prelude).
- Path dependencies between packages, declared in a `bone.package` manifest, and identities qualified by the dependency's directory (@packages, @identity).
- Coherence of implementations: an implementation lives in the package of its trait or of its type (`BONE-TYPE-040`, @traits).
- Lambdas, `function(x: Int64) -> Int64 { … }`, which capture values when they are created (@lambdas), and the prelude's `map`, `filter`, `fold` and `sort_by` (@prelude).
- Open callbacks in the recursion check: a lambda belongs to its function, and a call through an effect-row callback adds no edge (@recursion).
- Self-describing built modules, `bone run module.wasm`, and a stable module interface, version 1 (@wasm).
- A JavaScript host for built modules, `host/bone.mjs` (@wasm).
- `main` in `host/bone.mjs`, which returns the exit status `bone run` would use, so every host agrees on it (@entry).
- Standard error: the prelude capability `ErrorConsole`, served by `bone run`, built modules (the import `ErrorConsole.write`, added to module interface version 1) and `host/bone.mjs`, and the field `error_console` of the JSON run result, which is now version 2 (@host, @wasm).
- Failure raised by the host: a host operation may fail with an error of its row, and may return a capability it mints that derives from its receiver (@host-failure).
- Directories: the prelude capabilities `ReadDirectory` and `Directory`, granted by name with `bone run --dir=NAME=PATH`, with paths that cannot leave the directory and symbolic links never followed; `subdirectory` and `read_only` attenuate one with a capability the host mints (@host, @host-files).
- Module interface version 2: an import of an operation that can fail returns an outcome object, a capability the host mints is a handle the module boxes, and the imports of the directory operations; version 1 modules still run (@wasm).
- Module interface version 3: a module may use the WebAssembly 2.0 feature set, tail calls and exception handling, and its memory's default maximum is 4 GiB instead of 1 GiB; modules of versions 1 and 2 still run (@wasm).
- `--max-memory=N` for `bone run` and `bone test`: a memory limit of N MiB on the WebAssembly memory. Exceeding the memory limit is reported as `memory limit exceeded` at the entry point, where it was `Wasm memory limit exceeded` at the start of the program's first file (@execution-limits, @wasm).
- A violated `requires` of an operation of a prelude capability is reported at the program's call (@text).
- `bone contracts --evidence`: whether each function's contract held when it was run (@evidence-status).
- `bone contracts --stats` names contracts that say nothing and public functions with no postcondition (@empty-contracts).
- `bone contracts <package> <target>…` shows the named declarations and the contracts they depend on; `--calls` adds those their bodies call (@contracts-selection).
- `bone diff` checks the new contract on test and generated inputs and compares the behavior of both versions, and lists only the changes that evidence leaves open; a changed function that kept its contract and behaved as before is named in the summary (@bone-diff).
- Generated inputs start with boundary values, among them those a refinement states; failing inputs are shrunk; `--seed N` draws other inputs (@diff-inputs).
- `bone patch` reports the contract check and the behavior comparison, and rejects a patch that newly breaks a contract unless given `--accept-broken` (@bone-patch).
- The trailing-comma rule of `bone fmt` (@canonical).
- In-place update of unshared lists, maps and texts, with amortized constant-time append (@runtime-representation).
- Destructuring `let`, `let … else`, patterns in `for` and quantifier headers, alternatives `p | q`, and `Int64` range patterns (@destructuring, @for, @patterns).
- Binding tests `e is some(x)` in conditions, `&&` chains and guards (@patterns).
- Bare `return` in a function whose result type is `()` (@functions).
- The integer functions `bit_and`, `bit_or`, `bit_xor`, `bit_not`, `shift_left`, `shift_right`, `shift_right_logical`, `min`, `max`, `abs` and `clamp` (@expressions), and the text functions `pad_start` and `ascii_upper` (@text).
- `bone test` names the false part of a false test, with the operands of a comparison (@tests).
- `slice(list, start, end)`, a copy of part of a list, written in Bone in the prelude (@lists).
- Boundaries: `confine` and `deny` lines in `bone.package` say which modules and directories may hold a capability, checked by the compiler (`BONE-BOUNDARY-001` to `-005`) and reported by `bone contracts`, `bone diff` and `bone merge`; decided by the owner on 2026-12-19 (@boundaries).

== Changed

- The name: Sol is now Bone, with the extension `.bone`, the command `bone`, the prelude module `bone.prelude` and diagnostic codes `BONE-…` (@files, @prelude).
- The version: the specification's version is now the language's version, v0.1, instead of a document number of its own (@purpose).
- Failure as an effect and the prelude `Option`, agreed in v0.3, are implemented (@failure, @option).
- A `fails` line with `when` is a guard, tried in order on entry, whose error is written in full (`AccountError.frozen`); the body no longer restates it (@failure-contracts).
- `try` covers the outermost operation of its operand only (@calling-try).
- Loop `invariant` and `decreases` clauses are checked at run time (@loops).
- An entry point's parameters are the program's inputs: capabilities supplied by the host, and data parameters of any type read from the program arguments (@entry).
- A refined entry argument is checked by the program itself, and a false predicate is `BONE-RUNTIME-REFINEMENT-VIOLATION` (@entry).
- `Console` and `Configuration` are declared in the prelude; the host recognizes them by type, and an entry point that takes another capability does not start (`BONE-RUN-003`, @host).
- The separators are enforced: a newline between statements, a newline or a comma between `match` and `recover` arms, effect-row entries and contract conditions (@lexical).
- A line that begins with `-` starts a new `match` or `recover` arm (@patterns).
- A newline ends an expression before `(` and `{` as it did before `[`: a line that begins with `(` is no longer a call, so arms may begin with tuple patterns and blocks may end with tuples, and a block statement may follow any statement (`BONE-PARSE-015` is retired) (@lexical).
- An implementation method or an interface implementation's operation may declare fewer effects than its declaration (@traits, @interfaces).
- Type parameters range over data only; a capability or a function is not a type argument (@generics).
- Function values not bound to a capability are copyable data (@value-semantics).
- A record, or an enum with no base case, that contains itself is rejected (@records).
- A text literal's bytes must be well-formed UTF-8, and an escape must name a Unicode scalar value (@lexical).
- A rendered text writes the control characters other than line feed, carriage return and tab as `\u{h}`, in `bone` and the JavaScript host (@unhandled).
- Every `Int64` overflow, including negating the smallest value, reports `checked Int64 arithmetic overflow` (@expressions).
- `panic` and failure messages are printed whole (@runtime-errors).
- A value may be dropped where nothing uses it, including at the end of a loop body, an `if` without `else` and a `()` function; a dropped value that is not `()` and that no call that passes `inout` or has effects produced is rejected (`BONE-TYPE-043`, @expressions).
- An argument may read a place that its call takes `inout`, wherever it is written, including in a lambda's capture; no argument may change it, before the `inout` argument or after it (@parameter-modes).
- `Bytes` is a source of `for` and the quantifiers, each byte an `Int64` from 0 to 255; `for` over a `Text` stays `BONE-TYPE-037`, whose message now names `to_bytes` and `code_points` (@for, @bytes).
- `bone test` runs the root package's tests only (@packages).
- Native back ends are left open, without LLVM, instead of ruled out (@later).
- Callbacks that use capabilities, which v0.3 planned, are deferred past v0.1 (@callbacks, @not-part).
- The WebAssembly back end frees memory during an entry call by counting references, and decides in-place update by the rule of @runtime-representation (@wasm, @collection-values).
- A runtime error in the prelude's own code is located at the call that entered the prelude, in the program's source, as a violated prelude `requires` already was (@runtime-errors).
- More recursion needs no measure: a name bound by `let` or `let … else` from a part, the value of a `match`, `if` or block whose branches are parts, a call of a pure helper that returns a part of its argument, a call that passes the chosen parameter on unchanged as long as such calls form no cycle, and a one-field variant built around a strict part are parts of a parameter (@recursion).
- Every violation of the purity rule for predicates is `BONE-CONTRACT-002`, also in a guard and the body of a quantifier, which reported `BONE-EFFECT-010` (@purity).
- Contract clauses, refinements and the bodies of quantifiers reject one list of statements, `return`, `fail`, `panic`, `loop`, `while`, `for`, `break` and `continue`, as `BONE-PARSE-022`, decided by the owner on 2026-12-15: `continue` in the body of a quantifier was `BONE-PARSE-001`, `return` in a contract clause `BONE-CONTRACT-002`, and `unreachable` and `require` there, `BONE-PARSE-022` before, now reach the contract checks (@purity).
- `match` and `recover` guards and a loop's `invariant` and `decreases` clauses reject the same statements as `BONE-PARSE-022`, decided by the owner on 2026-12-15: they were `BONE-CONTRACT-002` there, and `break` and `continue` in a loop's own clauses are reported once, not also as `BONE-PARSE-001` (@purity).
- `BONE-OWNERSHIP-004` reports only an argument passed `inout` that is not a place that may be written, and says which kind it is; moving a capability out of a `borrow` or `inout` parameter is `BONE-OWNERSHIP-006` (@parameter-modes).

- An element of a list or map may be passed as a `borrow` argument or receiver, and is copied; it was `BONE-OWNERSHIP-004` (@mutation).
- Each lambda is a node of the recursion check's call graph, no longer part of the function that contains it, decided by the owner on 2026-12-15. A call through a name known to hold a lambda has an edge to that lambda only, and any other call through a function value edges to the functions, operations and lambdas whose type matches the value's, so a program that calls a lambda it bound to a `let`, or passes one to a function that calls a value of its type, no longer needs `diverge`. Lambdas that call each other in a cycle with no function on it are `BONE-CONTRACT-006` unless the function that contains them declares `diverge`; this closes recursion through a lambda alone, which put its function on a cycle whose measure was never checked (@recursion).
- At run time a lambda on a cycle is an activation of it: it passes on the measure of the cycle's most recent activation, no longer the measure its function had when it created the lambda, which let a lambda re-enter the cycle for ever with the same value, and it may follow a lambda of its cycle on the call stack only when the graph has a path from that lambda to it through lambdas alone, and not again before a function of its cycle runs (`BONE-RUNTIME-DECREASES-VIOLATION`, @recursion). Until December 15, 2026, the lambda below had to contain it, which stopped a lambda that called another declared beside it, though the measures decreased; decided by the owner on 2026-12-15.
- A capability operation with a body taken as a value, other than as the callee of a call, counts as naming a function in the recursion check, through an interface every operation that implements it, decided by the owner on 2026-12-15; passing `counter.next` to a function that calls it put no edge in the graph (@recursion).
- The recursion check reports reaching its search limit as `BONE-CONTRACT-007`, which `BONE-CONTRACT-006` reported (@recursion).
- A refined type's predicate is a node of the recursion check's call graph, with an edge to it from every construction and record update of the type and from an entry point whose arguments can hold it. A cycle through a predicate is `BONE-CONTRACT-006` at the type; a predicate that constructed its own type ran until the call-depth limit in the interpreter and was `BONE-WASM-001` in the WebAssembly back end. Decided by the owner on 2026-12-15 (@recursion).

- The WebAssembly backend is the compiler written in Bone, which `bone` embeds, built from a seed; the backend written in C and Binaryen are removed, and so is the front end written in C, and with them `-O`, which `bone build`, `bone run` and `bone test` now refuse until there is an optimizer (@wasm). A false test's conjunct is reported from the module of tests (@tests). Decided by the owner on 2026-12-16 and 2026-12-19.
- Rules the compilers enforced without this document saying so are stated, decided by the owner on 2026-12-20: trait methods, implementation methods and capability operations have no type parameters and no effect-row parameter, and only a function's type parameter carries a trait bound (@generics, @traits); a function with type parameters or an effect-row parameter cannot call itself by name (`BONE-TYPE-019`, @recursion); and an assignment cannot lose the sources of the capabilities it stores, and a tuple with a part whose sources are not known has none known (`BONE-AUTHORITY-001`, @mutation).
- `bone run` and `bone test` run WebAssembly only: `bone run` checks the program with the compiler `bone` embeds, builds the module `bone build` would write and runs it, and `bone test` builds the package's module of tests and runs each test; the option `--wasm` is removed, and passing it is a usage error like any unknown option. Decided by the owner on 2026-12-20 (@wasm, @tests).
- A step of `--max-steps` is one unit of the engine's fuel, about one WebAssembly instruction, and the default limit is 160,000,000,000 steps; the step limit is reported at the entry point, or at the test for `bone test`, and a call of `bone diff` may take 1,600,000 steps. Decided by the owner on 2026-12-20 (@execution-limits, @diff-inputs).
- `bone patch` runs functions as WebAssembly, as `bone diff` does: only those that a change reaches, and at most 100. Decided by the owner on 2026-12-20 (@bone-patch, @bone-diff).
- `bone diff` runs functions as WebAssembly. It runs only those that a change reaches, and at most 100; it says on how many inputs a function did not finish, and where only the new version did not; it does not compare a function whose types of parameters, result or error changed, or whose result holds a function or a capability; and it marks an input that a test makes. Decided by the owner on 2026-12-20 (@bone-diff, @diff-inputs).
- `bone contracts --evidence` runs functions as WebAssembly. It runs those that take `Bytes` too, reads the bounds a refinement states on fields, says on how many inputs a function did not finish or returned, marks an input that a test makes, and has the limits of @diff-inputs. Decided by the owner on 2026-12-20 (@evidence-status, @diff-inputs).

== Removed

- `handle … with` handlers, replaced by passing a capability that implements the same interface (@removed-forms).
- `derives_from` in a wrapper declaration, replaced by `from` (@removed-forms).
- The `Arguments` capability and `bone run --i64`, replaced by typed entry parameters (@entry).
- The built-in `Result` with `ok` and `err`, the compiler-known `Option`, the `?` operator, and `success =>` and `failure =>` postconditions (@failure).
- `unreachable because { … }`; plain `unreachable` remains (@defects).
- `function Type.name` declarations (@functions).
- The planned dot call on ordinary functions; trait methods are the only dot calls (@not-part).
- Named arguments out of declaration order (`BONE-TYPE-030`, @functions).
- Uninitialized `var` and `modify` blocks (@bindings).
- `region` blocks, `open enum` and the `edition` line (@not-part).
- The interpreter's contract-ignoring policy (@not-part).
- The `bone effects` command and versioned `bone inspect` schemas (@inspection).
- The reference interpreter, and with it `bone run --wasm` and `bone test --wasm`: the specification and the program corpus's expected outputs are the reference (@execution-limits, @wasm).
- The interpreter's value, text and host-call budgets, and the codes `BONE-RUNTIME-NO-MATCH`, `BONE-RUNTIME-TEXT-LIMIT` and `BONE-RUNTIME-HOST-CALL-LIMIT`: matching is exhaustive and the pattern of a `let` without `else` irrefutable, so no value goes unmatched, and `BONE-RUNTIME-VALUE-LIMIT` is the memory limit alone. Decided by the owner on 2026-12-20 (@execution-limits, @codes).
- Embedding through the compiler's C interface; a program whose entry point needs other capabilities is hosted by a WebAssembly host (@host).

= Diagnostics and conventions <diagnostics>

== Diagnostics

Every diagnostic has a code of the form `BONE-AREA-NNN` (for example `BONE-PARSE-001`, `BONE-TYPE-002`, `BONE-EFFECT-005`, `BONE-OWNERSHIP-001`, `BONE-CONTRACT-006`), a severity, a message and one or more source locations. Runtime errors use codes such as `BONE-RUNTIME-REQUIRE-VIOLATION`. With `--diagnostic-format=json` compilation diagnostics are a JSON array:

```json
[{"schema":"bone.diagnostic/1","code":"BONE-TYPE-002","severity":"error",
  "message":"invalid operand types for binary operator",
  "locations":[{"file":"chain.bone","start":{"line":2,"column":56},
                "end":{"line":2,"column":65},"role":"primary"}]}]
```

*Spans.* A location covers the span of source it names: for an expression, from its first byte to its last. The span of a parenthesized expression includes its parentheses, so a diagnostic or runtime error at `(a + 1)` in `(a + 1) * 2` is located at the `(`, the multiplication spans from the `(` to the `2`, and the false conjunct `(1 < 2) == (3 < 2)` of a test is shown whole (@tests). Decided by the owner on 2026-12-19. It applies to references too: a name in parentheses is a parenthesized expression, whether it names a local, as `(x)` does, or a declaration, as `(read)` does in `(read)(x)`, so a diagnostic at it, such as an unresolved name, is located at the `(`, and so is the reference to it that `bone inspect` lists (@inspection). Decided by the owner on 2026-12-19.

*Reporting.* Every diagnostic is reported; there is no limit on their number. No two diagnostics have the same code, location and message. An expression whose type cannot be determined because of an error already reported takes any type without further error. An operator, `return` or condition with such an operand reports nothing more: where `e` is such an expression, `e && 5` reports nothing. In a call such an argument fits its parameter, and the rest of the call is still checked: in `f(e, "x")` a wrong `"x"` is reported. Of a call whose callee is such an expression, only the errors inside its arguments are reported. Decided by the owner on 2026-12-21. A written type with an error in it takes any type as well, and so does what is declared with it: the representation of a `distinct` or `refined` type, the target of an implementation, and the errors of an effect row with a wrong `fails<E>`. So none of these is reported when only the wrong type causes it: an entry point's parameter or result (`BONE-ENTRY-003`); the receiver of a method (`BONE-TYPE-021`), or the signature of a method or operation compared with its trait's or interface's (`BONE-TYPE-023`); a method that no type but the wrong target of an implementation has (`BONE-TYPE-021`), or a bound that only such an implementation may satisfy (`BONE-TYPE-022`); a `try`, `fail`, `recover` arm or `fails` line that does not agree with a row that has a wrong `fails<E>` (`BONE-FAIL-002` to `BONE-FAIL-007`); and a `match` without arms on a value whose type may be empty, depending on the wrong type (`BONE-MATCH-001`). What is an error whatever the wrong type stands for is still reported, such as a `borrow` parameter of an entry point, a parameter too many, or a `match` with arms that misses a value. Decided by the owner on 2026-12-21. A command reports its diagnostics in source order: by file in package order (the root package's files, then each dependency's, each package's files in byte order of their paths), then by line and column of the primary location; diagnostics at one location are ordered by code, then by message. Decided by the owner on 2026-12-20.

*Phases.* A package is checked in phases: loading and syntax; names; types, and then boundaries; effects; contracts; dropped values and ownership; recursion. When a phase reports an error, the later phases do not run, so every diagnostic is about the program as written rather than a consequence of an earlier error. Each code belongs to a phase, listed with the code (@codes). Decided by the owner on 2026-12-20.

*Ownership.* Ownership is checked in every function, test and lambda. Each error is reported, except that a moved local is reported once, at its first use after the move. Decided by the owner on 2026-12-20.

*Syntax errors.* After a lexical or syntax error, nothing more is reported, and parsing resumes, at the next line that begins in column 1 with `public`, `private`, `@`, `record`, `enum`, `type`, `capability`, `trait`, `implementation`, `test`, or `function` not followed by `(`. A declaration word that does not start in column 1, such as the `function` of a method in a trait, an implementation or a capability, begins no such line. The part of a file between two such lines therefore has at most one lexical or syntax error, the first one found: a lexical error when there is one, since a file is read into tokens before it is parsed. An error found at the first token of such a line, as when a function's body is missing, is in the part before that line, and parsing resumes at the line. A text, character or raw text literal whose bytes are not well-formed UTF-8 is one `BONE-LEX-007`, at the first byte that is not part of a well-formed sequence. A syntax error's message ends with what was found at its location, `found =`, or `found end of file` at the end; the end of the file is located just after its last byte, at column 1 of the next line when the file ends with a line feed. Decided by the owner on 2026-12-20.

*Words.* A message names a type as source writes it, `Point`, `Option<Int64>`, `()`, `T`, `function(Int64) -> Bool effects { pure }`, and the type of expressions that do not complete as `never`. Messages use the words of this specification. Decided by the owner on 2026-12-20.

Among the type checker's codes, `BONE-TYPE-030` reports named arguments out of declaration order, `BONE-TYPE-031` a record or enum that contains itself, `BONE-TYPE-032` a type argument that is or holds a capability or a function, `BONE-TYPE-033` a type name used as a value, `BONE-TYPE-039` an `inout` marker missing where an argument or receiver is `inout`, or written where it is not, and `BONE-TYPE-040` an implementation declared in neither the package of its trait nor the package of its type (@packages). `BONE-RESOLVE-015` reports a module path that begins with the name of a dependency of its package. `BONE-PARSE-031` reports `inout` written somewhere other than before a call argument or a method call. `BONE-EFFECT-009` reports an implementation method with an effect its trait's method does not declare, and `BONE-EFFECT-011` an operation with an effect its interface's operation does not declare (@traits, @interfaces); `BONE-TYPE-023` reports a capability that does not conform to the interface it names. `BONE-CONTRACT-006` reports a loop that can repeat, or a recursive function, with neither a measure nor `diverge`, lambdas that call each other in a cycle in a function without `diverge`, and a refined type whose predicate lies on a cycle of calls (@loops, @recursion). `BONE-RUN-003` reports an entry point that takes a capability `bone run` does not supply (@host). Among the contract codes, `BONE-CONTRACT-002` reports an impure predicate, including one that calls a function or operation that takes an `inout` argument.

Failure as an effect has its own family of codes:

#spec-table(
  (1.25fr, 2.6fr),
  ([Code], [Meaning]),
  (
    ([`BONE-FAIL-001`], [A call that can fail is not marked with `try`.]),
    ([`BONE-FAIL-002`], [`try` on a call or update that cannot fail.]),
    ([`BONE-FAIL-003`], [An error propagates out of a function that does not declare it.]),
    ([`BONE-FAIL-004`], [`fail`, or the error of a `fails` guard, with a type the function does not declare.]),
    ([`BONE-FAIL-005`], [`recover` arms are not exhaustive for an error type they mention.]),
    ([`BONE-FAIL-006`], [A `recover` arm neither yields the call's result type nor leaves; with a success arm, the arms do not produce one common type.]),
    ([`BONE-FAIL-007`], [An error pattern fits none, or more than one, of the error types; a `name: Type` arm whose type is neither the result type nor an error type of the call; a bare name that names the result type and also fits an error type; a `fails` block on something that cannot fail.]),
    ([`BONE-FAIL-008`], [A call that can fail where the code must be pure, including the error or condition of a `fails` guard.]),
    ([`BONE-FAIL-009`], [A type that cannot be an error type.]),
    ([`BONE-FAIL-010`], [`recover` on a call whose errors are still being inferred.]),
    ([`BONE-FAIL-011`], [A `recover` arm names a type that is both the result type and an error type of the call.]),
    ([`BONE-FAIL-012`], [A guard on the success arm.]),
    ([`BONE-TYPE-033`], [A type name used as a value, such as the error of a guard.]),
    ([`BONE-PARSE-027`], [`try` not directly before a call or record update; `recover` without arms.]),
    ([`BONE-RESOLVE-013`], [A module named `bone.prelude`.]),
    ([`BONE-RUNTIME-FAILS-VIOLATION`], [The body failed with an error no line of the `fails` block allows (runtime).]),
    ([`BONE-RUNTIME-UNHANDLED-FAILURE`], [A failure reached the host (runtime).]),
  ),
)

Loop clauses (@loops) and recursion measures (@recursion) have these runtime codes:

#spec-table(
  (1.25fr, 2.6fr),
  ([Code], [Meaning]),
  (
    ([`BONE-RUNTIME-INVARIANT-VIOLATION`], [A condition of a loop's `invariant` was false at the head of the loop (runtime).]),
    ([`BONE-RUNTIME-DECREASES-VIOLATION`], [A loop's `decreases` measure was negative, or no smaller, when the body ran again; or a recursive function's measure was no smaller than its caller's on the same cycle, or that caller's was negative; or a lambda on a cycle was entered while the cycle's most recent activation was a lambda with no path to it through lambdas alone, or entered again before a function of its cycle (runtime).]),
  ),
)

Texts, bytes, lists, maps, `for` and quantifiers have these codes:

#spec-table(
  (1.25fr, 2.6fr),
  ([Code], [Meaning]),
  (
    ([`BONE-LEX-002`], [A text literal with no closing quote on its line; a raw text literal with a malformed delimiter, or with no closing `)`, delimiter and `"`.]),
    ([`BONE-LEX-003`], [An unknown escape in a text or character literal; an unterminated block comment.]),
    ([`BONE-LEX-004`], [A malformed hexadecimal literal.]),
    ([`BONE-LEX-005`], [A malformed character literal: empty, more than one character, or no closing quote on its line.]),
    ([`BONE-LEX-006`], [A malformed `\u{…}` escape, or one whose value is a surrogate or above `0x10FFFF`.]),
    ([`BONE-LEX-007`], [A text, character or raw text literal whose bytes are not well-formed UTF-8: one for the literal, at its first such byte.]),
    ([`BONE-PARSE-028`], [`@intrinsic` on something other than a function or a type.]),
    ([`BONE-PARSE-029`], [A list or map literal that mixes elements and `key: value` entries.]),
    ([`BONE-PARSE-030`], [A malformed `for` or quantifier header, among them a range written with `..=`.]),
    ([`BONE-RESOLVE-014`], [`@intrinsic` outside the prelude.]),
    ([`BONE-TYPE-020`], [A generic function, or an enum variant with a payload, used as a value.]),
    ([`BONE-TYPE-034`], [A prelude function that is intrinsic or declared several times used as a value; no declaration of an overloaded prelude name such as `length` or `get` takes a first argument of the given type.]),
    ([`BONE-TYPE-035`], [The element, key or value type of a literal cannot be told, an element does not have it, or `[]` and `[:]` are confused.]),
    ([`BONE-TYPE-036`], [Indexing something other than a list, map or bytes, or with an index of the wrong type.]),
    ([`BONE-TYPE-037`], [A `for` or quantifier source that is not a list, bytes, map or range; a map entry not named by a pair of patterns; range bounds that are not `Int64`; a quantifier body of the wrong type.]),
    ([`BONE-TYPE-038`], [A list or map written or matched as a record.]),
    ([`BONE-TYPE-041`], [An element of a bytes literal, or of `p += [...]` on bytes, that is not an `Int64`, a constant outside 0 to 255, or a character literal of 128 or more.]),
    ([`BONE-TYPE-025`], [Also: assigning to a loop variable, through a place not rooted in a `var` or `inout` parameter, or to `.value`.]),
    ([`BONE-OWNERSHIP-004`], [Also: an element of a list or map passed as `inout`, or the `.value` of a distinct or refined value passed as `inout`. No longer: an element passed as `borrow`, which is copied (decided by the owner on 2026-12-15).]),
    ([`BONE-CONTRACT-003`], [Also: `old(…)` that mentions a name the contract binds outside it, such as a quantifier's.]),
    ([`BONE-RUNTIME-INDEX-OUT-OF-RANGE`], [A list or bytes index outside `0 .. length - 1` (runtime).]),
    ([`BONE-RUNTIME-BYTE-OUT-OF-RANGE`], [A byte outside 0 to 255 in a bytes literal or append (runtime).]),
    ([`BONE-RUNTIME-KEY-NOT-FOUND`], [Reading a map key that is absent (runtime).]),
  ),
)

Patterns have these codes:

#spec-table(
  (1.25fr, 2.6fr),
  ([Code], [Meaning]),
  (
    ([`BONE-MATCH-004`], [A pattern that can fail to match where only an irrefutable one is allowed: a `let` without `else`, the header of a `for` loop or a quantifier.]),
    ([`BONE-PARSE-032`], [A pattern after `var`.]),
    ([`BONE-MATCH-003`], [The alternatives of a pattern bind different names, or one name with different types.]),
    ([`BONE-PARSE-016`], [Also: a range bound that is not an `Int64` literal; a half-open range whose high bound is a character literal; `||` in a pattern; a type name or `name: Type` among alternatives in `recover`; alternatives in a `fails` line.]),
    ([`BONE-MATCH-001`], [Also: an empty range, or a closed range with `low > high`; an unreachable alternative; an `else` block after a pattern that always matches.]),
  ),
)

Binding tests, bare `return` and the clauses of a function (decided by the owner on 2026-12-15) have these codes:

#spec-table(
  (1.25fr, 2.6fr),
  ([Code], [Meaning]),
  (
    ([`BONE-PARSE-034`], [A pattern after `is` that binds names where the test is not a conjunct: under `!` or `||`, or the operand of another operator.]),
    ([`BONE-PARSE-016`], [No longer: a pattern after `is` that binds names.]),
    ([`BONE-TYPE-004`], [Also: a bare `return` in a function whose result type is not `()`.]),
    ([`BONE-PARSE-008`], [A clause written twice. For a second `requires` or `ensures` the message is `a function has one ensures clause; write each condition on its own line in it`.]),
  ),
)

Lambdas (@lambdas) have these codes:

#spec-table(
  (1.25fr, 2.6fr),
  ([Code], [Meaning]),
  (
    ([`BONE-PARSE-033`], [A lambda with a name, with an `authority`, `requires`, `ensures`, `fails` or `decreases` clause, without a result type, or with a parameter that has no type.]),
    ([`BONE-TYPE-042`], [A value that must be data and is or holds a capability or a bound operation: a lambda's parameter or result, a capability's data field (@capabilities).]),
    ([`BONE-TYPE-025`], [Also: assigning to a captured name.]),
    ([`BONE-OWNERSHIP-004`], [Also: passing a captured name as `inout`.]),
    ([`BONE-CONTRACT-003`], [Also: `old` or `result` inside a lambda, even one written in a contract.]),
  ),
)

Dropped values and the places a call takes (decided by the owner on 2026-12-15) have these codes:

#spec-table(
  (1.25fr, 2.6fr),
  ([Code], [Meaning]),
  (
    ([`BONE-TYPE-043`], [A value dropped in statement position that is not `()` and not the result of a call that passes an `inout` argument or has a non-empty effect row. For `==` the message adds: `did you mean '='?`]),
    ([`BONE-TYPE-002`, `BONE-TYPE-004`, `BONE-TYPE-008`], [No longer: a loop body, the block of an `if` without `else`, or a `()` function body that ends in a value.]),
    ([`BONE-OWNERSHIP-002`], [Also: an argument passes `inout` a place that overlaps an `inout` or `borrow` argument of the same call, wherever it is written.]),
    ([`BONE-OWNERSHIP-003`], [An argument assigns to, or moves a capability out of, a place its call takes as `inout` or `borrow`. No longer: reading such a place, or capturing it in a lambda.]),
  ),
)

Predicates and the arguments a call takes `inout` (decided by the owner on 2026-12-15) have these codes:

#spec-table(
  (1.25fr, 2.6fr),
  ([Code], [Meaning]),
  (
    ([`BONE-CONTRACT-002`], [Also: every violation of the purity rule (@purity) in a `match` or `recover` guard or the body of a quantifier, wherever it is written, other than the statements the parser rejects (`BONE-PARSE-022`).]),
    ([`BONE-EFFECT-010`], [No longer: a guard or the body of a quantifier that breaks the purity rule. It still reports effect authority that is missing or static.]),
    ([`BONE-OWNERSHIP-004`], [An argument or receiver passed `inout` that is not a place that may be written: an element of a list or map, the `.value` of a distinct or refined value, a captured name, a `let` binding or a name a pattern binds, a by-value or `borrow` parameter, or a temporary value (@parameter-modes). No longer: moving a capability out of a parameter.]),
    ([`BONE-OWNERSHIP-006`], [A capability or bound capability operation moved out of a `borrow` or `inout` parameter, `Self` or a wrapper's source in its operations, a lambda's capture included.]),
    ([`BONE-PARSE-001`], [No longer: a `break` or `continue` outside a loop that is already `BONE-PARSE-022`, in a predicate (@purity).]),
    ([`BONE-PARSE-022`], [One of the statements the parser rejects in a predicate, `return`, `fail`, `panic`, `loop`, `while`, `for`, `break` and `continue`, in a contract clause, a refinement predicate or its error, the body of a quantifier, a `match` or `recover` guard, or a loop's `invariant` or `decreases` clause, at any depth outside a lambda (@purity). No longer: `unreachable` and `require` in a contract clause or refinement, which are `BONE-CONTRACT-002`.]),
  ),
)

Boundaries (@boundaries, decided by the owner on 2026-12-19) have a family of codes of their own. A malformed `confine` or `deny` line is not one of them: it stops the load, as a malformed `dependency` line does.

#spec-table(
  (1.25fr, 2.6fr),
  ([Code], [Meaning]),
  (
    ([`BONE-BOUNDARY-001`], [A declaration holds a capability that a manifest line does not allow where it lies.]),
    ([`BONE-BOUNDARY-002`], [A capability given as an interface that may be held in a place where the capability may not.]),
    ([`BONE-BOUNDARY-003`], [A manifest line names no capability.]),
    ([`BONE-BOUNDARY-004`], [A module place matches no module of the packages the manifest names, or a directory place no source file of its package.]),
    ([`BONE-BOUNDARY-005`], [A `deny` covers the module that declares the capability.]),
  ),
)

Type parameters, the recursion of generic functions and the authority of returned values and of places (decided by the owner on 2026-12-20) have these codes:

#spec-table(
  (1.25fr, 2.6fr),
  ([Code], [Meaning]),
  (
    ([`BONE-PARSE-018`], [A malformed or misplaced list of type parameters and an effect-row parameter: an empty one; a default; `_` as a name; a second effect-row parameter, or a type parameter after it; any on a trait, a capability, a trait method, an implementation method or a capability operation; an effect-row parameter on anything but a function; a trait bound on anything but a function's type parameter, or on an effect-row parameter (@generics, @traits).]),
    ([`BONE-TYPE-019`], [A function with type parameters or an effect-row parameter that calls itself by name, directly or through functions it calls by name. At the function's name (@recursion).]),
    ([`BONE-AUTHORITY-001`], [A returned capability whose sources are not exactly the parameter its `authority` clause names, or for `derives_from Self` in a wrapper the wrapper's source, or that has sources, or sources not known, when the function has no `authority` clause or the operation is not declared `derives_from Self` (@wrappers); a returned bound operation or lambda that carries authority whose sources are not the one its `authority` clause names, or that a function without the clause returns (@wrappers); an assignment to a field or tuple element that holds a capability or a bound operation; an assignment to a whole `var` local or `inout` parameter whose type holds one, of a value whose sources are not known or are not those of the value it replaces (@mutation).]),
    ([`BONE-AUTHORITY-002`], [A capability literal, or `with` on a capability, outside the module that declares the capability (@capabilities, @record-update).]),
    ([`BONE-AUTHORITY-003`], [A capability that implements `Authority`, at the name after the colon: `no capability implements Authority; every Authority comes from the entry point or a test`. Such a capability is not checked for conformance (`BONE-TYPE-023`), so this is its one error (@capabilities).]),
  ),
)
Reaching a limit of the compiler has a code of its own in each area, as `BONE-RESOLVE-004`, `BONE-EFFECT-004` and `BONE-CONTRACT-004` do for the depth of an expression. The recursion check (decided by the owner on 2026-12-15) has this code:

#spec-table(
  (1.25fr, 2.6fr),
  ([Code], [Meaning]),
  (
    ([`BONE-CONTRACT-007`], [The search for a parameter of each function on a cycle that recursion passes only parts of exceeded the compiler's limit of 100,000 steps (@recursion). `BONE-CONTRACT-006` no longer reports it.]),
  ),
)

A mistake is reported once: a function whose body misuses failure is not also reported at its callers. `BONE-FAIL-001`, `-002`, `-003` and `-008` are decided when every function's errors are known.

`bone run` with JSON output prints one `bone.run-result` object, version 2 (outcome, exit status, the program's standard output and standard error in base64 as `console` and `error_console`, diagnostic); `bone test` prints one `bone.test-results` object, version 1 (each test's label, status and diagnostic, and totals; a `false` test also has `"conjunct"`: the `offset`, `line` and `column` of its first false conjunct and, for a comparison, the `operator` and the rendered `left` and `right` operands, or `null` when the second evaluation finds none false). Load and usage failures use `bone.cli-error`.

== Codes <codes>

Every code a command reports is listed here once, with the phase that reports it, or each phase when more than one does, and its meaning, which is the one any table above gives it. Decided by the owner on 2026-12-20.

#spec-table(
  (1.25fr, 1fr, 2.6fr),
  ([Code], [Phase], [Meaning]),
  (
    ([`BONE-LEX-001`], [loading and syntax], [A byte that begins no token, outside a literal or comment; a NUL byte anywhere, in a literal or comment as well; in a comment, the first byte that is not part of a well-formed UTF-8 sequence (@lexical).]),
    ([`BONE-LEX-002`], [loading and syntax], [A text literal with no closing quote on its line; a malformed or unterminated raw text literal.]),
    ([`BONE-LEX-003`], [loading and syntax], [An unknown escape; an unterminated block comment.]),
    ([`BONE-LEX-004`], [loading and syntax], [A malformed hexadecimal literal.]),
    ([`BONE-LEX-005`], [loading and syntax], [A malformed character literal: empty, more than one character, or no closing quote on its line.]),
    ([`BONE-LEX-006`], [loading and syntax], [A malformed `\u{…}` escape, or one whose value is not a Unicode scalar value.]),
    ([`BONE-LEX-007`], [loading and syntax], [A literal whose bytes are not well-formed UTF-8: one per literal, at the first byte not part of a well-formed sequence.]),
    ([`BONE-PACKAGE-001`], [loading and syntax], [A package with no source file (@packages).]),
    ([`BONE-PARSE-001`], [loading and syntax], [A token other than the one the grammar requires, and every other syntax error no code below names: two statements on one line, `is` beside another comparison, an annotation argument that is not a quoted text, a record update or import group that names nothing, a `break` or `continue` outside a loop or not last in its block.]),
    ([`BONE-PARSE-002`], [loading and syntax], [A `{` without its `}`.]),
    ([`BONE-PARSE-003`], [loading and syntax], [Something other than a declaration at the top level of a file.]),
    ([`BONE-PARSE-004`], [loading and syntax], [A file that does not begin with its `module` line.]),
    ([`BONE-PARSE-006`], [loading and syntax], [An empty list of type arguments, `<>`.]),
    ([`BONE-PARSE-008`], [loading and syntax], [A clause written twice.]),
    ([`BONE-PARSE-009`], [loading and syntax], [A function's clauses out of the order `authority`, `effects`, `writes`, `requires`, `ensures`, `fails`, `decreases`.]),
    ([`BONE-PARSE-010`], [loading and syntax], [Types nested deeper than the compiler's limit of 256.]),
    ([`BONE-PARSE-011`], [loading and syntax], [An expression missing where one is required, including a refinement predicate or its error; a `for` or a range `a .. b` used as a value.]),
    ([`BONE-PARSE-012`], [loading and syntax], [An `if` used as a value without `else`.]),
    ([`BONE-PARSE-013`], [loading and syntax], [Expressions nested deeper than the compiler's limit of 256.]),
    ([`BONE-PARSE-016`], [loading and syntax; types], [A malformed pattern (@patterns); a malformed `authority` clause: written twice, on a function whose result is neither a capability nor a function type, or naming something other than a capability parameter or `Self`; a capability's source that is not a capability. The type checker reports a type name among the alternatives of a `recover` arm, and an alternative that matches none of the call's error types.]),
    ([`BONE-PARSE-017`], [loading and syntax], [`old` or `result` outside an `ensures` clause, or in a `fails` guard; a malformed contract block, an empty `requires`, `ensures` or `writes` block, or a `fails` block with no line (@preconditions, @write-sets).]),
    ([`BONE-PARSE-018`], [loading and syntax], [A malformed or misplaced list of type parameters (@generics).]),
    ([`BONE-PARSE-019`], [loading and syntax], [A clause the declaration cannot have: `authority` on a trait or implementation method; `writes` on anything but a top-level function; `requires` on an implementation method or on an operation of a capability that implements an interface; `decreases` without a body; a trait or implementation method without `effects`; a capability some of whose operations have bodies and some not; an operation without a body in a capability that has a source, implements an interface or has a data field (@capabilities).]),
    ([`BONE-PARSE-020`], [loading and syntax], [A malformed `invariant` or `decreases` clause: empty, badly separated, a measure of more than one expression, a loop with two of either, `invariant` after `decreases`; two `@stable` or two `@intrinsic` annotations on one declaration.]),
    ([`BONE-PARSE-021`], [loading and syntax], [`borrow` or `inout` anywhere but before a parameter's type; `public`, `private` or an annotation before `test`.]),
    ([`BONE-PARSE-022`], [loading and syntax], [A statement the parser rejects in a predicate (@purity).]),
    ([`BONE-PARSE-024`], [loading and syntax], [A tuple type or expression with one element, named elements or more than 16 elements; a tuple index with a leading zero.]),
    ([`BONE-PARSE-025`], [loading and syntax], [`@entry` with an argument.]),
    ([`BONE-PARSE-026`], [loading and syntax], [Two `@entry` annotations on one declaration.]),
    ([`BONE-PARSE-027`], [loading and syntax], [`try` not directly before a call or record update; `recover` without arms (@failure).]),
    ([`BONE-PARSE-028`], [loading and syntax], [`@intrinsic` on something other than a function or a type.]),
    ([`BONE-PARSE-029`], [loading and syntax], [A list or map literal that mixes elements and `key: value` entries.]),
    ([`BONE-PARSE-030`], [loading and syntax], [A malformed `for` or quantifier header.]),
    ([`BONE-PARSE-031`], [loading and syntax], [`inout` written somewhere other than before a whole call argument or a method call.]),
    ([`BONE-PARSE-032`], [loading and syntax], [A pattern after `var`.]),
    ([`BONE-PARSE-033`], [loading and syntax], [A malformed lambda (@lambdas).]),
    ([`BONE-PARSE-034`], [loading and syntax], [A pattern after `is` that binds names where the test is not a conjunct.]),
    ([`BONE-RESOLVE-001`], [names], [A declaration whose name, or a test whose label, repeats an earlier one of its module; a record, enum, distinct or refined type, capability or trait named `Int64`, `Bool` or `Text`.]),
    ([`BONE-RESOLVE-002`], [names; types], [A name that names nothing in scope, including `_` read as a value. The type checker reports a bare name at the top of a `match` arm that is not a variant.]),
    ([`BONE-RESOLVE-003`], [names], [Two bindings of one name in one scope: two parameters, two names in one pattern, two tests of one expression; an operation's parameter with the name of its capability's source or of a data field (@capabilities).]),
    ([`BONE-RESOLVE-004`], [names], [An expression nested deeper than the compiler's limit of 256, or lambdas nested deeper than 64.]),
    ([`BONE-RESOLVE-005`], [names], [Two type parameters, or a type parameter and the effect-row parameter, of one declaration with one name.]),
    ([`BONE-RESOLVE-006`], [names], [A function type whose row names an effect-row parameter its function does not declare.]),
    ([`BONE-RESOLVE-007`], [names], [An interface, a trait of an implementation or a trait bound that names no capability or trait.]),
    ([`BONE-RESOLVE-008`], [names], [An import of a module that does not exist.]),
    ([`BONE-RESOLVE-009`], [names], [An import of a name its module does not declare, or declares ambiguously.]),
    ([`BONE-RESOLVE-010`], [names], [An import of a private declaration.]),
    ([`BONE-RESOLVE-011`], [names], [A name imported twice, or ambiguously.]),
    ([`BONE-RESOLVE-012`], [names], [An imported name that the importing module also declares.]),
    ([`BONE-RESOLVE-013`], [names], [A module named `bone.prelude`.]),
    ([`BONE-RESOLVE-014`], [names], [`@intrinsic` outside the prelude, or naming nothing the compiler supplies.]),
    ([`BONE-RESOLVE-015`], [names], [A module path that begins with the name of a dependency of its package.]),
    ([`BONE-IDENTITY-001`], [names], [`@stable` on a declaration that is not named and public (@identity).]),
    ([`BONE-IDENTITY-002`], [names], [A `@stable` token that is empty or holds a character other than an ASCII letter, a digit, `.`, `_`, `-`, `:` or `/`.]),
    ([`BONE-IDENTITY-003`], [names], [Two `@stable` tokens equal within a package.]),
    ([`BONE-ENTRY-001`], [names], [An `@entry` function that is not public, has type parameters, has no body or has no declared closed row; it is not counted as an entry point (@entry).]),
    ([`BONE-ENTRY-002`], [names], [Each valid `@entry` function after the first, in package order.]),
    ([`BONE-ENTRY-003`], [types], [An entry point whose result is neither `()` nor `Int64`, or with a parameter that is `borrow` or `inout`, or that is neither data nor a capability without a source, such as the six prelude capabilities the host knows (@entry); a capability without a source that the host does not supply is `BONE-RUN-003` (@host).]),
    ([`BONE-TYPE-002`], [types], [A value whose type does not fit where it is used: an initializer, an assigned value, an operand; a `panic` message that is not `Text`; a `let … else` block that does not leave.]),
    ([`BONE-TYPE-003`], [types], [A condition of `if`, `while` or `require`, or a guard, that is not `Bool`.]),
    ([`BONE-TYPE-004`], [types], [A returned value, or a body, whose type is not the result type; a bare `return` in a function whose result type is not `()`.]),
    ([`BONE-TYPE-005`], [types], [An argument whose type is not its parameter's.]),
    ([`BONE-TYPE-006`], [types], [A call with the wrong number of arguments.]),
    ([`BONE-TYPE-007`], [types], [Expressions, or loops, nested deeper than the compiler's limit of 256.]),
    ([`BONE-TYPE-008`], [types], [Branches of an `if` or arms of a `match` that do not produce one type.]),
    ([`BONE-TYPE-009`], [types], [A type that names no type, `_` as a type, type arguments on a type parameter or of the wrong number, a generic type named without them, or `capability` before something other than a capability.]),
    ([`BONE-TYPE-010`], [types], [A call of something that is not a function.]),
    ([`BONE-TYPE-011`], [types], [A record literal of a type that is not a record; `with` on a value that is not a record, a distinct or refined type over one, or a capability, or on a record that holds a capability or a function.]),
    ([`BONE-TYPE-012`], [types], [A named argument that names no parameter, a parameter given twice, a positional argument after a named one, or a named argument in a call of a function value.]),
    ([`BONE-TYPE-013`], [types], [A record field declared twice; a record literal or update with a field that is unknown, missing, given twice or of the wrong type; a data field of a capability declared twice, or with the name of the source or of an operation; a capability literal or update with a data field that is unknown, missing, given twice or of the wrong type (@capabilities).]),
    ([`BONE-TYPE-014`], [types], [A variant, or a payload field, declared twice; an unknown variant; a payload argument that is unknown, missing, extra, given twice, of the wrong type or positional after a named one.]),
    ([`BONE-TYPE-015`], [types], [An operation, or an operation's parameter, declared twice; an unknown operation; a name after `.` on a capability that is neither a data field nor an operation, such as its source; an interface constructed; a capability constructed with the wrong source, or whose sources form a cycle; an operation called, or taken as a value, on a capability whose sources are not known, such as one read from a field of a record or enum, returned by a call of a function value or in a tuple that a call returns; such a capability given for the parameter that the `authority` clause of a function whose result is a function type names (@capabilities, @wrappers, @mutation).]),
    ([`BONE-TYPE-016`], [types], [Type arguments that cannot be inferred, written for a declaration that has none, or of the wrong number; a generic distinct or refined type constructed without type arguments.]),
    ([`BONE-TYPE-017`], [types], [Two different types inferred for one type parameter of a call.]),
    ([`BONE-TYPE-018`], [types], [A type parameter of a generic call that is not inferred.]),
    ([`BONE-TYPE-019`], [types], [A function with type parameters or an effect-row parameter that calls itself by name (@recursion).]),
    ([`BONE-TYPE-020`], [types], [A generic function, or an enum variant with a payload, used as a value.]),
    ([`BONE-TYPE-021`], [types], [A method call with no trait method for its receiver, or more than one, or whose receiver does not match; a trait method used other than in a call; a trait method whose first parameter is not `self`; a tuple index out of range or not written as a number, or a number used as a record field.]),
    ([`BONE-TYPE-022`], [types], [A type argument that does not implement the trait of its bound; in a trait's clauses, `Self` for a bound other than the trait (@abstraction-contracts).]),
    ([`BONE-TYPE-023`], [types], [An implementation that misses a method of its trait, adds one, declares one twice or changes its signature, repeats another implementation, or is for something other than one concrete type: `Int64`, `Bool`, `Text`, `()`, a tuple of concrete types, or a record, enum, distinct or refined type whose type arguments are concrete; a capability that names a capability that is not an interface after its colon, or does not conform to the interface it names (@interfaces).]),
    ([`BONE-TYPE-024`], [types], [A distinct or refined type whose representation is or holds a capability, or is itself through other distinct and refined types; a construction that does not take exactly one positional argument of the representation's type (@distinct, @refined).]),
    ([`BONE-TYPE-025`], [types], [An assignment to a place not rooted in a `var` or an `inout` parameter, or to a data field of a capability (@mutation).]),
    ([`BONE-TYPE-027`], [types], [Equality of capabilities, of functions, or of values that hold one (@equality).]),
    ([`BONE-TYPE-028`], [types], [A pattern that binds a name to a value that is not data.]),
    ([`BONE-TYPE-029`], [types], [An integer literal outside the range of `Int64`.]),
    ([`BONE-TYPE-030`], [types], [Named arguments out of declaration order.]),
    ([`BONE-TYPE-031`], [types], [A record or enum that contains itself so that no value of it can exist.]),
    ([`BONE-TYPE-032`], [types], [A type argument that is or holds a capability or a function; an implementation for such a type of a trait with a clause in which `Self` is, or is inside, a type argument (@abstraction-contracts).]),
    ([`BONE-TYPE-033`], [types], [A type name used as a value.]),
    ([`BONE-TYPE-034`], [types], [A prelude function that cannot be a value used as one; an overloaded prelude name with no declaration for the first argument's type.]),
    ([`BONE-TYPE-035`], [types], [A collection literal whose element, key or value type cannot be told or does not fit, or `[]` and `[:]` confused.]),
    ([`BONE-TYPE-036`], [types], [Indexing something other than a list, map or bytes, or with an index of the wrong type.]),
    ([`BONE-TYPE-037`], [types], [A malformed `for` or quantifier source, binding or body (@for, @quantifiers).]),
    ([`BONE-TYPE-038`], [types], [A list or map written or matched as a record.]),
    ([`BONE-TYPE-039`], [types], [An `inout` marker missing where an argument or receiver is `inout`, or written where it is not.]),
    ([`BONE-TYPE-040`], [types], [An implementation declared in neither the package of its trait nor that of its type.]),
    ([`BONE-TYPE-041`], [types], [An element of a bytes literal, or of `+=` on bytes, that is not an `Int64`, a constant outside 0 to 255, or a character literal of 128 or more (@bytes).]),
    ([`BONE-TYPE-042`], [types], [A value that must be data and is or holds a capability or a bound operation: a lambda's parameter or result, a capability's data field (@lambdas, @capabilities).]),
    ([`BONE-TYPE-043`], [dropped values and ownership], [A value dropped in statement position that may not be dropped silently.]),
    ([`BONE-TYPE-044`], [types], [A test parameter of a capability type other than `Authority`, at the parameter's type: `a test takes only capability Authority, not capability Console` (@tests). A capability of the program named `Authority` is named after its module, as `BONE-AUTHORITY-002` names one (@capabilities): `a test takes only capability Authority, not capability main::Authority`. Decided by the owner on 2026-12-23.]),
    ([`BONE-MATCH-001`], [types], [A pattern that cannot match the type it is matched against; a `match` that is not exhaustive; an unreachable arm or alternative; an `is` test that always holds (@patterns).]),
    ([`BONE-MATCH-002`], [types], [A pattern nested deeper than the compiler's limit of 64, or a `match` whose analysis exceeds the compiler's limit.]),
    ([`BONE-MATCH-003`], [names; types], [Alternatives of a pattern that bind different names (names) or one name with different types (types).]),
    ([`BONE-MATCH-004`], [types], [A pattern that can fail to match where only an irrefutable one is allowed.]),
    ([`BONE-FAIL-001`], [types], [A call that can fail not marked with `try` (@failure).]),
    ([`BONE-FAIL-002`], [types], [`try` on a call or update that cannot fail.]),
    ([`BONE-FAIL-003`], [types], [An error that propagates out of a function that does not declare it.]),
    ([`BONE-FAIL-004`], [types], [`fail`, or the error of a `fails` guard, with a type the function does not declare.]),
    ([`BONE-FAIL-005`], [types], [`recover` arms not exhaustive for an error type they mention.]),
    ([`BONE-FAIL-006`], [types], [A `recover` arm that neither yields the call's result type nor leaves, or arms with no common type.]),
    ([`BONE-FAIL-007`], [types], [An error pattern or `recover` arm that fits no error type of the call, or more than one; a `fails` block on something that cannot fail.]),
    ([`BONE-FAIL-008`], [types], [A call that can fail where the code must be pure.]),
    ([`BONE-FAIL-009`], [types], [A type that cannot be an error type.]),
    ([`BONE-FAIL-010`], [types], [`recover` on a call whose errors are still being inferred.]),
    ([`BONE-FAIL-011`], [types], [A `recover` arm that names a type that is both the result type and an error type of the call.]),
    ([`BONE-FAIL-012`], [types], [A guard on the success arm.]),
    ([`BONE-AUTHORITY-001`], [types], [A returned capability or an assignment whose authority is not the one required; a returned bound operation or lambda that carries authority whose sources are not the one its `authority` clause names, or that a function without the clause returns (@wrappers, @mutation).]),
    ([`BONE-AUTHORITY-002`], [types], [A capability literal, or `with` on a capability, outside the module that declares the capability (@capabilities, @record-update).]),
    ([`BONE-AUTHORITY-003`], [types], [A capability that implements `Authority` (@capabilities).]),
    ([`BONE-BOUNDARY-001`], [boundaries], [A declaration that holds a capability a manifest line does not allow where it lies (@boundaries).]),
    ([`BONE-BOUNDARY-002`], [boundaries], [A capability given as an interface that may be held where the capability may not.]),
    ([`BONE-BOUNDARY-003`], [boundaries], [A manifest line that names no capability.]),
    ([`BONE-BOUNDARY-004`], [boundaries], [A place in a manifest line that matches no module or source file.]),
    ([`BONE-BOUNDARY-005`], [boundaries], [A `deny` that covers the module that declares the capability.]),
    ([`BONE-EFFECT-001`], [types; effects], [A malformed row: an effect listed twice, or `pure` with another effect or with an argument.]),
    ([`BONE-EFFECT-002`], [effects], [A call, or a `panic`, with effects its caller does not declare: one per call, naming them.]),
    ([`BONE-EFFECT-003`], [effects], [An argument that the callee's effects name, of a capability whose sources are not known (@mutation).]),
    ([`BONE-EFFECT-004`], [effects], [Expressions nested deeper than the compiler's limit of 256.]),
    ([`BONE-EFFECT-005`], [effects], [A public function, a capability operation, or a trait or implementation method without an `effects` clause (@rows).]),
    ([`BONE-EFFECT-006`], [effects], [A function value whose row is not contained in the row its expected type allows (@callbacks).]),
    ([`BONE-EFFECT-007`], [effects], [A function value given for a function type whose row is not an effect-row parameter, when its effects are on a capability or it carries authority (a bound operation, or a lambda that captures a capability, a bound operation or a value that holds one), other than as a result under `derives_from`; for an effect-row parameter, a function value with effects on its own parameters, or any function value given other than as a call's argument (@callbacks).]),
    ([`BONE-EFFECT-008`], [effects], [A misused effect-row parameter: in a result type or the type of an `inout` parameter, not in its function's row, given an authority, not determined or inferable from a parameter of function type; a callee's row that is still unknown and not in the caller's declared row (@callbacks).]),
    ([`BONE-EFFECT-009`], [effects], [An implementation method with an effect its trait's method does not declare; a trait method whose effects depend on its parameters or `Self`.]),
    ([`BONE-EFFECT-010`], [types; effects], [An effect whose authority is missing or is not a capability parameter, such as a path to a declaration; an effect on a capability in the row of a function type, except that the row of a result type may name the parameter its `authority` clause names, or `Self` (@callbacks, @wrappers).]),
    ([`BONE-EFFECT-011`], [effects], [An operation with an effect its interface's operation does not declare.]),
    ([`BONE-CONTRACT-001`], [types; contracts], [A contract condition or loop invariant that is not `Bool`; a measure that is not one `Int64`.]),
    ([`BONE-CONTRACT-002`], [effects; contracts], [A predicate that breaks the purity rule (@purity).]),
    ([`BONE-CONTRACT-003`], [loading and syntax; types; effects; contracts], [`old` or `result` where it does not apply: outside `ensures`, in a loop clause, a refinement or a lambda, `old` nested or of `result`; `old(…)` that mentions a name the contract binds.]),
    ([`BONE-CONTRACT-004`], [effects; contracts], [A predicate nested deeper than the compiler's limit of 256.]),
    ([`BONE-CONTRACT-006`], [contracts; recursion], [A loop that can repeat with neither a measure nor `diverge` (contracts); recursion with neither, or a cycle through a predicate (@loops, @recursion).]),
    ([`BONE-CONTRACT-007`], [recursion], [The recursion check's search exceeded the compiler's limit (@recursion).]),
    ([`BONE-CONTRACT-008`], [contracts], [A public function that returns a value or has an `inout` parameter and states no `ensures` clause (@preconditions).]),
    ([`BONE-CONTRACT-009`], [contracts], [A condition that says nothing (@vacuity).]),
    ([`BONE-CONTRACT-010`], [contracts], [A narrowing or minting of a capability with data fields without an `ensures` block (@vacuity).]),
    ([`BONE-CONTRACT-011`], [contracts], [A public function with an `inout` parameter of a record or tuple type and no `writes` clause (@write-sets).]),
    ([`BONE-CONTRACT-012`], [contracts], [A write that the declared write set does not cover (@write-sets).]),
    ([`BONE-CONTRACT-013`], [types], [A malformed `writes` path: not an `inout` parameter, no such field or element, given twice, or inside another path (@write-sets).]),
    ([`BONE-OWNERSHIP-001`], [dropped values and ownership], [A use of a local after its value was moved, or a moved local given a value again (@value-semantics).]),
    ([`BONE-OWNERSHIP-002`], [dropped values and ownership], [Overlapping places in one call where one is `inout` (@parameter-modes).]),
    ([`BONE-OWNERSHIP-003`], [dropped values and ownership], [An argument that assigns to, or moves a capability out of, a place its call takes.]),
    ([`BONE-OWNERSHIP-004`], [dropped values and ownership], [An argument or receiver passed `inout` that is not a place that may be written.]),
    ([`BONE-OWNERSHIP-005`], [dropped values and ownership], [A capability or bound operation moved in a guard.]),
    ([`BONE-OWNERSHIP-006`], [dropped values and ownership], [A capability or bound operation moved out of a `borrow` or `inout` parameter, `Self` or a wrapper's source in its operations, a lambda's capture included.]),
    ([`BONE-RUN-001`], [`bone run`, `bone build`], [A program with no `@entry` function.]),
    ([`BONE-RUN-002`], [`bone run`], [An entry point's `Int64` result outside 0 to 255 (@entry).]),
    ([`BONE-RUN-003`], [`bone run`, `bone build`], [An entry point that takes a capability the host does not supply (@host).]),
    ([`BONE-FMT-001`], [`bone fmt`], [The formatter's output does not lex, changes the tokens or is not stable: a fault of the formatter.]),
    ([`BONE-INTERNAL-…`], [any], [A fault of the compiler, including running out of memory, not of the program.]),
    ([`BONE-RUNTIME-REQUIRE-VIOLATION`], [running], [A `requires` condition that is false at a call.]),
    ([`BONE-RUNTIME-ENSURE-VIOLATION`], [running], [An `ensures` condition that is false when the function returns.]),
    ([`BONE-RUNTIME-FAILS-VIOLATION`], [running], [A body that failed with an error no line of its `fails` block allows (@failure-contracts).]),
    ([`BONE-RUNTIME-REFINEMENT-VIOLATION`], [running], [A value that does not satisfy the predicate of its refined type (@refined).]),
    ([`BONE-RUNTIME-INVARIANT-VIOLATION`], [running], [A loop's `invariant` that is false at the head of the loop (@loops).]),
    ([`BONE-RUNTIME-DECREASES-VIOLATION`], [running], [A loop's or a recursion's measure that is negative or no smaller (@loops, @recursion).]),
    ([`BONE-RUNTIME-PANIC`], [running], [`panic` (@defects).]),
    ([`BONE-RUNTIME-REACHED-UNREACHABLE`], [running], [Reaching `unreachable` (@defects).]),
    ([`BONE-RUNTIME-INTEGER-OVERFLOW`], [running], [`Int64` arithmetic whose result does not fit (@expressions).]),
    ([`BONE-RUNTIME-DIVISION-BY-ZERO`], [running], [`/` or `%` by zero.]),
    ([`BONE-RUNTIME-INDEX-OUT-OF-RANGE`], [running], [An index or a position outside a list or text (@lists, @text).]),
    ([`BONE-RUNTIME-BYTE-OUT-OF-RANGE`], [running], [A byte value outside 0 to 255 (@bytes).]),
    ([`BONE-RUNTIME-KEY-NOT-FOUND`], [running], [Reading a key a map does not hold (@maps).]),
    ([`BONE-RUNTIME-UNHANDLED-FAILURE`], [running], [A failure that reached the host (@unhandled).]),
    ([`BONE-RUNTIME-TYPE-INVARIANT`], [running], [A host operation's result or error that is not of a type the operation returns or fails with (@host).]),
    ([`BONE-RUNTIME-HOST-ERROR`], [running], [A host operation the host could not carry out, with no error the operation declares.]),
    ([`BONE-RUNTIME-STEP-LIMIT`], [running], [The step limit exceeded (@execution-limits).]),
    ([`BONE-RUNTIME-CALL-DEPTH-LIMIT`], [running], [The call depth limit exceeded (@execution-limits).]),
    ([`BONE-RUNTIME-VALUE-LIMIT`], [running], [The memory limit exceeded (@execution-limits).]),
    ([`BONE-RUNTIME-INTERNAL`], [running], [A fault of the back end or the host, not of the program.]),
  ),
)

The "running" phase is `bone run` and `bone test` (@runtime-errors).

== Exit status

#spec-table(
  (1fr, 2.6fr),
  ([Status], [Meaning]),
  (
    ([0], [Success. For `bone run`, the entry point returned `()` or 0; other results from 1 to 255 are returned as is, by every host (@entry).]),
    ([1], [The input does not check, a test failed, a runtime error occurred, a patch was rejected, or a merge has conflicts.]),
    ([2], [Invalid usage: unknown option, missing operand, a malformed patch file, or program arguments that do not fit the entry point's parameters.]),
  ),
)

An entry point that returns 1 or 2 overlaps with the driver's own statuses; the diagnostic, or the JSON outcome, distinguishes them. A runtime error or an unhandled failure is status 1, and an `Int64` result outside 0 to 255 is `BONE-RUN-002` with status 1, in `bone run`, `bone run module.wasm` and `main` in `host/bone.mjs` alike.

== Naming conventions

Types, capabilities and traits use `UpperCamelCase`. Functions, parameters, fields, variants, modules and effect names use `snake_case`. Test labels are sentences. `@stable` tokens are dotted lowercase names ending in a version, `billing.discount.v1`.

#v(1em)
#align(center)[#text(size: 8pt, fill: taupe)[End of Design Specification v0.1 · Bad to the bone.]]
