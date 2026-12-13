#let navy = rgb("17243a")
#let blue = rgb("315a78")
#let gold = rgb("e7bb58")
#let pale-gold = rgb("fbf1d4")
#let pale-blue = rgb("edf4f8")
#let pale-green = rgb("edf6ef")
#let pale-red = rgb("faeeee")
#let ink = rgb("202733")
#let rule = rgb("c8d0d8")

#set document(
  title: "Sol Programming Language - Design Specification v0.3",
  author: "The Sol Project",
  date: datetime(year: 2026, month: 12, day: 13, hour: 12, minute: 0, second: 0),
  keywords: ("Sol", "programming language", "design specification", "effects", "contracts", "capabilities"),
)
#set page(
  paper: "us-letter",
  margin: (top: 0.78in, bottom: 0.72in, x: 0.78in),
  header: context {
    if counter(page).get().first() > 1 {
      set text(size: 7.5pt, weight: "semibold", fill: navy)
      grid(
        columns: (1fr, auto),
        [SOL PROGRAMMING LANGUAGE],
        [DESIGN SPECIFICATION v0.3],
      )
      v(-3pt)
      line(length: 100%, stroke: 0.5pt + rule)
    }
  },
  footer: context {
    if counter(page).get().first() > 1 {
      line(length: 100%, stroke: 0.5pt + rule)
      v(3pt)
      set text(size: 7.5pt, fill: blue)
      grid(
        columns: (1fr, auto),
        [v0.3 / December 13, 2026],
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
    #set text(size: 19pt, weight: "bold", fill: navy)
    #it
    #v(3pt)
    #line(length: 100%, stroke: 1.2pt + gold)
  ]
}
#show heading.where(level: 2): it => block(above: 1.05em, below: 0.35em)[
  #set text(size: 13pt, weight: "bold", fill: blue)
  #it
]
#show heading.where(level: 3): it => block(above: 0.8em, below: 0.25em)[
  #set text(size: 10.5pt, weight: "bold", fill: blue)
  #it
]
#show raw.where(block: true): it => block(
  width: 100%,
  inset: 9pt,
  radius: 2pt,
  fill: rgb("f4f6f8"),
  stroke: 0.4pt + rule,
  breakable: true,
)[#set align(left); #set text(font: "DejaVu Sans Mono", size: 7.35pt); #it]
#show table.cell.where(y: 0): set text(weight: "semibold", fill: white)
#show table: set par(justify: false)
#show figure.where(kind: "Listing"): set block(breakable: true)

#let callout(title, body, tone: pale-gold) = block(
  width: 100%,
  inset: (x: 10pt, y: 8pt),
  fill: tone,
  stroke: (left: 3pt + gold),
  radius: (right: 2pt),
  breakable: true,
)[#text(weight: "bold", fill: navy)[#title] #body]

// Status kinds: IMPLEMENTED, AGREED, PLANNED, SCHEDULED FOR REMOVAL.
#let status(kind, body) = {
  let fill = if kind == "IMPLEMENTED" { pale-green } else if kind == "SCHEDULED FOR REMOVAL" { pale-red } else { pale-blue }
  let accent = if kind == "IMPLEMENTED" { rgb("4b7d56") } else if kind == "SCHEDULED FOR REMOVAL" { rgb("9b5555") } else { blue }
  block(
    width: 100%, inset: 8pt, fill: fill,
    stroke: (left: 3pt + accent), radius: (right: 2pt), breakable: true,
  )[#text(size: 7.5pt, weight: "bold", fill: accent)[#kind] #body]
}

#let spec-table(columns, header, rows) = table(
  columns: columns,
  inset: 6pt,
  stroke: 0.45pt + rgb("8d98a5"),
  fill: (x, y) => if y == 0 { navy } else if calc.even(y) { rgb("f5f7f9") } else { white },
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
  #block(width: 1.1in, height: 0.11in, fill: gold, radius: 5pt)
  #v(0.24in)
  #text(size: 43pt, weight: "bold", fill: navy)[SOL]
  #v(0.12in)
  #text(size: 22pt, weight: "semibold", fill: blue)[Programming Language]
  #v(0.25in)
  #line(length: 70%, stroke: 0.8pt + rule)
  #v(0.25in)
  #text(size: 17pt, weight: "medium", fill: navy)[Design Specification]
  #v(0.43in)
  #box(inset: (x: 18pt, y: 10pt), fill: pale-gold, radius: 3pt)[
    #text(size: 14pt, weight: "bold", fill: navy)[Version 0.3]
  ]
  #v(0.25in)
  #text(size: 12pt)[December 13, 2026]
  #v(0.6in)
  #text(size: 10pt, weight: "bold", fill: blue)[A LANGUAGE FOR CONTRACT-BASED PROGRAMS]
  #v(1fr)
  #block(width: 85%, inset: 12pt, fill: pale-blue, stroke: 0.6pt + blue, radius: 3pt)[
    #text(size: 8.5pt, weight: "bold", fill: navy)[STATUS]
    #linebreak()
    #text(size: 9.5pt, weight: "semibold")[Draft. Not production-ready.]
    #linebreak()
    #text(size: 8pt)[Describes the language as decided. Every feature states whether it is implemented, agreed, planned, or scheduled for removal.]
  ]
]

#pagebreak()
#heading(level: 1, numbering: none, outlined: false)[Contents]
#outline(title: none, depth: 2, indent: 1.1em)

= Purpose

Sol (a working name) is a language for contract-based programs. A declaration's contract --- its types, effects, capabilities, `requires`, `ensures` and refinement predicates --- should say what the code means compactly enough that an agent or a reviewer can work from the contract instead of reading the implementation. A contract uses far less of an agent's context window than source text, and it makes the consequences of a change reviewable as a _contract delta_ rather than a line diff.

Three properties make that work, and every feature in this document is judged by them:

+ *Contracts are compact.* Tooling shows the contract surface of a package in a fraction of the size of its source (`sol contracts`, Chapter 11).
+ *Contracts are trustworthy.* Every accepted clause is checked, and each clause carries an honest evidence status. An unchecked claim is never presented as checked.
+ *Contracts are strong enough to carry meaning.* The language can state real postconditions over real data, not only sign checks on integers.

== Design rules

- *Authority is explicit.* A program can affect the outside world only through capability values it was handed. Importing a module grants names, never authority.
- *Effects are part of a function's type.* Public functions declare what they may do; private ones have it inferred.
- *Data has value semantics.* Values are copied, aggregates are immutable, and mutation is local (Chapter 5). There are no references, lifetimes or destructors.
- *Failure is an effect.* A function that can fail says so in its effect row; callers mark the call (Chapter 7).
- *Contracts are checked at run time*, in every execution, by both back ends. Static proof is not part of the language.
- *One spelling.* There is one formatter and one canonical form, so diffs, fingerprints and merges are about meaning.
- *One target.* Programs run in the reference interpreter, which defines the semantics, and compile to WebAssembly with identical behavior.

== Reading this document

The words MUST, MUST NOT, SHOULD and MAY have their usual normative meaning. Every feature carries one of the following statuses, given in a status table at the end of each chapter or in a box next to the feature.

#spec-table(
  (1fr, 2.6fr),
  ([Status], [Meaning]),
  (
    ([Implemented], [The compiler accepts it, the reference interpreter executes it, and the WebAssembly backend compiles it with the same observable behavior (the program corpus checks this). Exceptions are stated where they apply.]),
    ([Agreed, not yet implemented], [The design is decided and written here; the implementation is in progress. No feature has this status at present.]),
    ([Planned], [The intent is decided; the syntax and details are not. This document says what is intended and does not invent syntax.]),
    ([Scheduled for removal], [The current compiler accepts it, but it is not part of the language. Appendix B lists every such feature with what replaces it.]),
    ([Later], [Not designed and not planned for now. Chapter 12 lists these with what each waits on.]),
  ),
)

Code listings are complete source files that the current compiler accepts, unless their caption says otherwise.

== Influences

Sol borrows deliberately: effect rows from Koka; `requires`, `ensures` and `old` from Eiffel and Dafny; refined types from Ada/SPARK subtype predicates and Liquid Haskell; algebraic data types and exhaustive matching from ML and Rust; `borrow` and `inout` parameter modes from Swift; capabilities from the object-capability tradition (E, Pony); declaration identity from Unison; one canonical format from Go. Appendix B records what was considered and left out, and why.

= The language at a glance

A small package with two files: a domain module with a contract, and an entry point that receives console authority.

#listing([`bank/account.sol`: data, a pure predicate, a contracted mutation, and a test.], ```sol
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
    withdraw(account, 30)
    account.balance == 70
}
```)

#listing([`bank/main.sol`: the entry point. Console output needs the `Console` capability.], ```sol
module bank.main

use bank.account.Account
use bank.account.State
use bank.account.can_withdraw
use bank.account.withdraw

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    var account = Account { balance = 100, state = State.active }
    if can_withdraw(account, 30) {
        withdraw(account, 30)
        console.write("paid\n")
    }
}
```) <main-file>

What the declarations say:

- `withdraw` is `pure`: it performs no effects. It changes only its `inout` argument, and the caller sees the new value when it returns.
- Its `requires` clause is the caller's obligation; its `ensures` clause is the implementation's. Both are checked every time it runs. `old(account.balance)` is the balance on entry.
- `launch` can write to the console only because the host passed it a `Console` capability, and its effect row says exactly that: `console.write<console>`.
- `sol test bank` runs the test; `sol run bank` prints `paid` and exits with status 0. Calling `withdraw(account, 300)` instead stops the program with `requires contract was not satisfied` at the failing clause.

`sol contracts bank` prints the contract surface: the same declarations with their bodies removed (@contracts-view shows the `bank.account` module). For these two files the view is 795 bytes against 1,342 bytes of source (59%); the view of `examples/expense_policy` is 32% of its source, and that of `examples/game_of_life`, which is mostly function bodies, 9%.

#listing([`sol contracts bank`, first module.], ```text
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

If a later version adds the precondition `amount <= 1_000` to `withdraw`, `sol diff` reports the change as a contract delta, not as changed lines:

#listing([`sol diff bank bank-new`.], ```text
changed  function       bank.account::withdraw  (public)
    requires added:      amount <= 1_000
    contract:            guarantees less / demands more (may break callers)

summary
  public API:      unchanged
  effects:         unchanged
  authority:       unchanged
  contracts:       0 compatible, 1 may break callers, 0 unknown
  failure:         unchanged
  implementation:  unchanged
  documentation:   unchanged
  tests:           unchanged
  behavior:        unknown (not analyzed)
```)

= Source text and syntax

== Files

A source file is UTF-8 text with the extension `.sol`. It begins with a `module` line, followed by `use` lines, followed by declarations in any order. The order of declarations has no meaning; the formatter keeps the author's order. @main-file is a typical file.

== Lexical rules

- *Identifiers* are ASCII: a letter or `_`, then letters, digits and `_`. Non-ASCII characters are allowed only in text literals and comments. By convention types and capabilities use `UpperCamelCase`; functions, fields, variants, modules and effect names use `snake_case`. The convention is not enforced.
- *Keywords* are reserved: `module use public private record enum type distinct refined where capability trait implementation for function borrow inout test effects requires ensures fails when pure require panic unreachable fail try recover let var return if else match true false loop while invariant decreases break continue`. The words `result`, `old`, `Self`, `authority` and `derives_from` have special meaning only in the positions described below.
- *Integer literals* are decimal and may use `_` between digits: `1_000_000`. A literal must fit in `Int64`.
- *Text literals* are written in double quotes. The escapes are `\n`, `\r`, `\t`, `\\` and `\"`; any other escape is an error. Braces in a text literal are ordinary characters.
- *Comments* are `// …` to the end of the line and `/* … */`, which nests. A `///` comment directly above a declaration is its documentation; it travels with the declaration in the contract view, in patches and in merges.
- Statements are separated by newlines. There are no semicolons.

== Canonical form <canonical>

`sol fmt` produces the one canonical spelling of a file: four-space indentation, normalized spacing around operators and delimiters, LF line endings, one final newline, and collapsed runs of blank lines. It keeps tokens, comments, declaration order and deliberate line breaks, and it never rewrites a file that does not parse. `sol fmt --check` reports files that are not canonical; `--stdout` prints one formatted file. Canonical text is what declaration fingerprints are computed from (Chapter 11), so formatting never changes a fingerprint. Multiline lists of fields, variants, parameters and arguments end with a trailing comma; single-line lists do not.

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
    ([`capability`], [A source of authority and its operations (@capabilities).]),
    ([`function`], [A function with its signature, effects and contract.]),
    ([`test`], [A named Boolean check run by `sol test` (@tests).]),
  ),
)

Two annotations exist: `@entry` marks the application entry point (@entry), and `@stable("token")` gives a public declaration an identity that survives renaming and moving (@identity).

== Functions and calls

A function declaration gives its name, optional type parameters, parameters with their types and modes, a result type, and then its clauses in this order, each at most once: `authority`, `effects`, `requires`, `ensures`, `fails` (Chapter 7). The body follows. A function whose result type is `()` may omit `return`; otherwise the body's last expression or a `return` gives the result.

#listing([Positional and named arguments.], ```sol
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

Arguments are positional or named. Named arguments MUST be written in declaration order, so that the written order is the evaluation order.

#status("SCHEDULED FOR REMOVAL", [The current compiler accepts named arguments in any order and evaluates them in declaration order, which can make the written order differ from the order of effects.])

*Method calls.* `value.name(arguments)` calls a trait method on `value` (@traits). A dot call on an ordinary function whose first parameter is `self` of a type declared in the same module is planned.

#status("SCHEDULED FOR REMOVAL", [The current compiler parses declarations of the form `function Type.name(self: Type, …)`, but they cannot be called with a dot, and calling them as `Type.name(…)` stops the compiler with an internal error. The form will be removed in favor of the planned dot call on ordinary functions.])

== Expressions and statements

`if`, `match` and blocks are expressions; a block's value is its last expression. Assignment, loops and the defensive statements are statements.

#spec-table(
  (1fr, 2.4fr),
  ([Form], [Meaning]),
  (
    ([`let x = e`, `let x: T = e`], [Immutable binding.]),
    ([`var x = e`, `var x: T = e`], [Mutable local (@bindings).]),
    ([`p = e`, `p += e` (`-=`, `*=`, `/=`, `%=`)], [Assignment to a place: a `var` local or `inout` parameter, or a field or tuple element path rooted in one. Compound assignment is checked `Int64` arithmetic.]),
    ([`if c { … } else { … }`], [Expression; without `else` it is a statement.]),
    ([`match e { pattern => e … }`], [Exhaustive match (@patterns).]),
    ([`while c { … }`, `loop { … }`], [Loops, with optional `invariant` and `decreases` clauses (@loops); `break` and `continue` apply to the innermost loop.]),
    ([`return e`], [Ends the function with a result.]),
    ([`panic "message"`, `require c else { … }`, `unreachable`], [Defensive stops (@defects).]),
    ([`fail e`, `try f(…)`, `try f(…) recover { pattern => e … }`], [Raising, propagating and recovering from a failure (Chapter 7).]),
  ),
)

Operators, from loosest to tightest binding: `||`; `&&`; the comparisons `== != < <= > >=`, which do not chain; `+ -`; `* / %`; unary `!` and `-`. `&&` and `||` evaluate their right operand only when needed. Arithmetic is on `Int64` and is checked: overflow, division by zero and remainder by zero are runtime errors. `<`, `<=`, `>` and `>=` apply to `Int64`; `==` and `!=` apply to every type with structural equality (@equality).

#status-table((
  ([Files, modules, lexical rules, keywords, comments, doc comments, digit separators], [Implemented]),
  ([ASCII-only identifiers], [Implemented (the lexer rejects non-ASCII bytes outside literals and comments)]),
  ([`sol fmt` canonical spacing, indentation and line endings], [Implemented]),
  ([Trailing-comma rule], [Planned: the formatter keeps commas as written]),
  ([Expressions, statements and operators above], [Implemented]),
  ([Named arguments in declaration order only], [Planned; any order is scheduled for removal]),
  ([Dot call on ordinary functions], [Planned]),
  ([`function Type.name` declarations], [Scheduled for removal]),
))

= Types and data

== Primitive types

#spec-table(
  (0.8fr, 2.6fr),
  ([Type], [Values and operations]),
  (
    ([`Int64`], [Signed 64-bit integers. Arithmetic is checked; overflow is a runtime error, never a wrap. This is the only integer type.]),
    ([`Bool`], [`true` and `false`, with `!`, `&&`, `||`.]),
    ([`Text`], [Immutable Unicode text. Today: literals and equality only. Concatenation, length, conversion to and from `Int64`, and ordering are planned with the data layer.]),
    ([`()`], [The unit type, with the single value `()`.]),
    ([never], [The type of expressions that do not complete: `return`, `panic`, a `require` fallback, a `match` with no arms. It has no values and no source spelling.]),
  ),
)

== Records <records>

A record is a nominal product type with named fields. It is constructed with every field given, by name; `Point { x, y }` is shorthand for `Point { x = x, y = y }`. Fields are read with `.`. Records are values: copying a record copies its contents, and two records are equal when their fields are equal.

A record MUST NOT contain itself, directly or through other records and tuples, since such a type has no finite values.

#status("PLANNED", [The current compiler accepts a record that contains itself; it should reject it.])

== Enums <enums>

An enum is a nominal sum type: a closed list of variants, each with zero or more named payload fields. A variant is constructed as `Shape.circle(radius = 2)` or positionally as `Shape.circle(2)`; a payloadless variant is written `State.active`. Matching an enum must cover every variant (@patterns).

#listing([Records, enums and matching.], ```sol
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

A variant test of the form "this value is that variant" is planned, so that a state precondition is one line instead of a `match`. Its syntax is not settled.

== Tuples

A tuple is a structural product of 2 to 16 elements: `(a, b)`, with type `(A, B)`. Elements are read with `.0`, `.1`, … up to `.15`. `()` is the unit value and `(e)` is grouping. Tuples have structural equality and may appear anywhere a type may, including public signatures.

#listing([Tuples.], ```sol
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

== Refined types <refined>

`type Percent = refined Int64 where self >= 0 && self <= 100` declares a type whose values are exactly the values of the representation that satisfy the predicate. `self` names the value. The predicate is pure (@purity) and MUST have type `Bool`.

Every construction `Percent(x)` evaluates the predicate; if it is false, the program stops with a refinement violation. Because the check happens at every construction, any `Percent` a function receives is known to satisfy it: a refined type is the most compact contract there is, stated once and checked everywhere.

#listing([Distinct and refined types.], ```sol
module identity

public type UserId = distinct Int64

public type Percent = refined Int64 where self >= 0 && self <= 100

public function admin() -> UserId effects { pure } {
    return UserId(1)
}

public function full() -> Percent effects { pure } {
    return Percent(100)
}
```)

Planned with the data layer: reading the underlying value of a distinct or refined value, and a validating constructor that fails with an error (`fails<E>`, Chapter 7) instead of stopping. Their syntax is not settled.

== Generics <generics>

Records, enums, distinct and refined types, and functions may have type parameters. In a type position every parameter is given explicitly (`Box<Int64>`). At a call, type arguments are inferred from the arguments, or all are given explicitly.

A value of a generic record or enum may be written without type arguments: `Option.some(3)`, `Option.none`, `Box { value = 1 }`. Each type parameter is taken from the expected type when that is an instance of the same generic type; a parameter still unknown is fixed by the first field or payload argument, in source order, whose declared type mentions it; a parameter still unknown after that is an error (`SOL-TYPE-016`). The expected type comes from a `return` or a body's final expression, a declared parameter, field or payload type, the target of an assignment, an annotated `let name: Type = value`, the other operand of `==` or `!=`, the other branch of an `if`, or an earlier arm of a `match` or `recover`. So `let empty = Option.none` is an error and `let empty: Option<Int64> = Option.none` is not.

*Type parameters range over data.* A type argument is a data type: a primitive, a record, an enum, a tuple, a distinct or refined type, or another type parameter. A capability type, or a type that contains a capability, is not a type argument. Generic code may therefore copy, compare and discard a value of type `T` like any other data.

Capabilities obey different laws --- each is a unique token of authority, tracked by the name that holds it --- so code that is generic over both could only carry a capability around, and doing so would hide the authority from the signature. A capability is held where its type says so: in a parameter, or in a field declared with a capability type. Abstraction over _which_ capability is the job of capability interfaces (@capabilities), and abstraction over what a callback may do is the job of the effect-row parameter.

#status("SCHEDULED FOR REMOVAL", [The current compiler accepts a capability as a type argument, but an operation called through it is rejected because its authority can no longer be named, and it treats every value of a type parameter as move-only in case it is a capability. Both go when the ownership checker is reduced to value semantics. A value of a generic record or enum is already copyable when everything it holds is, under its type arguments (an `Option<Int64>` copies like an `Int64`); only a value whose type still mentions a type parameter is not.])

#listing([A generic record and function.], ```sol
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

A trait names operations on data: equality-like comparisons, ordering, display. An `implementation` provides every operation of a trait for one concrete type. A type parameter may carry one trait bound, `<T: Display>`, and a call on a bounded value is resolved statically. Trait methods take `self: Self` first and declare their effects. Traits are for operations on data; abstraction over providers of authority uses capabilities (Chapter 6).

#listing([A trait-bounded generic function.], ```sol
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

== Pattern matching <patterns>

`match` tries its arms in order. Patterns are:

- `_`, which matches anything; `true` and `false`;
- an identifier, which binds the value;
- a variant with sub-patterns for its payload, `circle(radius)`; a payloadless variant is written bare at the top of an arm (`empty`) and as `empty()` inside another pattern, where a bare identifier is always a binding;
- a tuple of patterns, `(left, true)`;
- a record pattern, `Placed { shape, x = 0 }`, in which unnamed fields are not examined.

An arm may have a guard, `pattern if condition => value`. Guards are pure (@purity) and do not count toward exhaustiveness. A `match` MUST be exhaustive; an arm that can never be reached is an error. A `match` with no arms is allowed on an enum with no variants and has the never type. If a binding inside a pattern has the same name as a variant of the enum it would match, the compiler reports the collision instead of silently binding.

#listing([Nested patterns and a guard.], ```sol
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

`==` and `!=` are structural on `Int64`, `Bool`, `Text`, `()`, records, enums, tuples, and distinct and refined types whose representations have equality. Capabilities and function values have no equality.

== Collections

Planned with the data layer. `List<T>` will be an immutable list value: create an empty list, add an element, read the length, read an element (absent when out of range), replace an element, and iterate. `Map<K, V>` will be one immutable map with insertion-ordered iteration: empty, insert, look up, remove, length. A loop over the elements of a collection (`for x in xs`) is planned with them; it needs no `decreases` clause. Both types are written in Sol on a few compiler intrinsics. Their operations' syntax is not settled.

== Type annotations

Parameters, results and the fields of records and enums always have declared types. Local bindings are inferred. Public functions also declare their effects (@rows), so a public signature is complete without reading its body.

#status-table((
  ([`Int64`, `Bool`, `Text` literals and equality, `()`, never], [Implemented]),
  ([Text operations], [Planned (data layer)]),
  ([Records, enums, tuples, structural equality], [Implemented]),
  ([Rejecting a record that contains itself], [Planned (bug)]),
  ([Variant test], [Planned]),
  ([Distinct and refined types; checked construction], [Implemented]),
  ([Reading the underlying value; validating constructor], [Planned (data layer)]),
  ([Generics, traits with one bound, static dispatch], [Implemented]),
  ([Patterns, guards, exhaustiveness, zero-arm `match`], [Implemented]),
  ([`List<T>`, `Map<K, V>`, `for x in xs`], [Planned (data layer)]),
))

= Values, mutation and parameter modes

== Value semantics

This is the language's rule for data:

- *Data is copied.* Assigning a value, passing it, returning it or storing it in a record produces an independent copy. No two variables ever observe each other's changes.
- *Aggregates are immutable.* A record, enum value, tuple or text never changes once built. "Changing a field" of a `var` record builds a new record and stores it in that variable.
- *Mutation is local.* Only `var` bindings and `inout` parameters can be assigned, and only `inout` parameters carry a change back to the caller.
- *Only capabilities and, for now, function values are move-only.* Passing one by value moves it; using it again afterward is an error. Function values become freely copyable with the data layer.
- *There is no memory management in the language.* There are no reference values, no lifetimes, no destructors and no user-visible allocation. The runtime owns memory; because aggregates are immutable it may share them freely, so a copy costs nothing observable.

#listing([A copy is independent of the original.], ```sol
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

== Bindings <bindings>

`let` binds a name to a value for the rest of the block. `var` declares a mutable local, which MUST be initialized where it is declared. Expression-valued `if` and `match` initialize a binding in one step when the value depends on a condition.

#status("SCHEDULED FOR REMOVAL", [The current compiler also accepts an uninitialized `var x: T` followed by assignments on every path, and a `modify x { … }` block that makes an immutable binding temporarily assignable. Both are replaced by an initialized `var`.])

== Mutation

Assignment targets a _place_: a `var` local or an `inout` parameter, or a path of record fields and tuple elements rooted in one (`order.total = 0`, `pair.0 += 1`). Assigning to a place rebuilds the aggregates along the path and stores the new value in the local.

Record update --- a new record equal to an existing one except for the named fields --- is planned. It is the compact way for an `ensures` clause to say "everything else is unchanged". Its syntax is not settled.

== Parameter modes

#spec-table(
  (0.9fr, 2.6fr),
  ([Mode], [Meaning]),
  (
    ([by value (no keyword)], [The callee receives a copy. For a capability or function value, the argument is moved.]),
    ([`borrow T`], [The callee may read the argument but not move it. For data this is the same as by value; for a capability it lets the caller keep using it after the call.]),
    ([`inout T`], [The argument MUST be a place. The callee works on a copy; when it returns normally, the final value is written back to the place. A call that fails or stops writes nothing back.]),
  ),
)

Two arguments of one call MUST NOT name overlapping places if either is `inout`: `swap(pair.0, pair.1)` is allowed, `swap(pair.0, pair.0)` is not. An `inout` parameter is visible in the callee's `ensures` clause with its final value, and `old(…)` gives its value on entry.

#listing([`inout` and disjoint places.], ```sol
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
    swap(pair.left, pair.right)
    return pair
}

test "swap exchanges the fields" swapped() == Pair { left = 2, right = 1 }
```)

A marker at the call site that shows an argument is `inout` is planned; its syntax is not settled.

#status-table((
  ([Copying, immutable aggregates, local mutation], [Implemented]),
  ([Move-only capabilities and function values], [Implemented]),
  ([Function values usable more than once], [Planned (data layer)]),
  ([`let`, initialized `var`, place assignment, compound assignment], [Implemented]),
  ([Uninitialized `var`, `modify` blocks], [Scheduled for removal]),
  ([`borrow` and `inout`; overlap checking], [Implemented]),
  ([Record update], [Planned]),
  ([Call-site marker for `inout`], [Planned]),
))

The current ownership checker still performs analyses (partial moves, definite initialization, move-only treatment of generic values) that value semantics makes unnecessary. Reducing it to what `inout` overlap and capabilities need is scheduled with the removals.

= Effects and capabilities

== Effect rows

Every function type carries an effect row: the set of things the function may do besides computing its result. It is written `effects { … }`; `effects { pure }` and `effects { }` both mean the empty row. The order of entries in a row has no meaning.

#spec-table(
  (1fr, 2.4fr),
  ([Effect], [Meaning]),
  (
    ([`panic`], [May stop the program with a defect (@defects).]),
    ([`diverge`], [May not terminate. A loop that can repeat needs a `decreases` clause unless its function declares `diverge` (@loops).]),
    ([`fails<E>`], [May fail with an error of type `E` (Chapter 7).]),
    ([`name<c>`], [Performs the operation `name` on capability `c`, for example `console.write<console>`. Inside a capability's own operations, `Self` names the capability: `console.write<Self>`.]),
  ),
)

Effect names are dotted lowercase paths that name a resource and an action (`console.write`, `configuration.read`, `expense.decision.publish`). A program may name its own; only the standard host profile's names (@host) have meaning to the host. Every effect other than `panic`, `diverge` and `fails<E>` MUST be parameterized by a capability: there is no ambient effect.

== Declared and inferred rows <rows>

A public function MUST declare its row. A private function's row is inferred from its body, including through recursion. A declared row MUST contain every effect the body performs. A call performs the callee's row with its capability parameters replaced by the actual arguments.

`pure` means only "no effects". A pure function may still stop with a runtime error such as overflow; that is a defect, not an effect.

== Capabilities <capabilities>

An effect row says what may happen; a capability value says which authority enables it. A capability declaration lists operations:

- An operation without a body is provided by the host (@host).
- An operation with a body is ordinary Sol code that may use other capabilities it holds.

A function receives a capability as a parameter, `console: capability Console`, and calls its operations, `console.write("…")`. Capabilities come into a program only as parameters of the entry point; nothing else can create one from nothing. Capability operations may carry `requires` and `ensures` clauses, which are checked around every call, including calls served by the host.

#listing([A capability whose operation is served by the host, and one written in Sol.], ```sol
module clocks

capability Clock {
    function now() -> Int64 effects { clock.read<Self> }
    ensures { result >= 0 }
}

capability FixedClock {
    function now() -> Int64 effects { pure } {
        return 1_700_000_000
    }
}

function elapsed(clock: borrow capability Clock, start: Int64) -> Int64
effects { clock.read<clock> }
{
    return clock.now() - start
}
```)

== Restricting and returning capabilities

A capability wrapper declares a new capability built from exactly one source capability; its operations are Sol code that uses the source. It restricts authority without inventing any: `Self` effects of the wrapper count as effects on the original source.

A function that returns a capability states where it comes from with `authority { result derives_from p }`, and the checker verifies that the returned value derives from exactly that parameter.

#listing([A read-only view of a file capability.], ```sol
module files

capability Files {
    function read(path: Text) -> Text effects { filesystem.read<Self> }
    function write(path: Text, data: Text) -> () effects { filesystem.write<Self> }
}

capability ReadOnlyFiles derives_from source: capability Files {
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

Wrappers and the `authority` clause are implemented and kept for now. They will be revisited together with capability interfaces, which will express "this capability implements that interface from that source".

== Capability interfaces

Planned. A capability interface will let one capability stand in for another --- a fixed clock for a real clock, an in-memory store for a database --- by implementing the same operations. Substituting behavior in a test then means passing a different capability; no handler mechanism is needed. Interface operations will carry `requires` and `ensures`, so an abstraction has a contract to work from. The syntax is not settled.

#status("SCHEDULED FOR REMOVAL", [The current compiler accepts exact capability-backed handlers, `handle clock.read<clock> with fixed { … }`, which redirect one operation on one capability to a provider within a block. They are removed when capability interfaces exist.])

== Callbacks and the effect-row parameter

A function type is written `function(A, B) -> R effects { … }`. A function may take one effect-row parameter, `<effects E>`, use it in the rows of its callback parameters, and include it in its own row; a call infers `E` from the callbacks it passes.

#listing([An effect-polymorphic higher-order function.], ```sol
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

Today the row parameter can carry `panic`, `diverge` and `fails<E>`; a call through a callback with an open row is written without `try` (Chapter 7). Extending it to capability effects, so that higher-order functions can take callbacks that use capabilities, is planned.

== What the capability model guarantees

- Code cannot perform a host operation without holding the capability for it, and the capability can only have come from the entry point.
- Every public signature shows the effects a call may have and the capability each one is performed on. Pure code cannot log, read a clock or consult configuration.
- Imports grant names, never authority, and there is no hidden clock, locale, environment or global state.
- Contracts, including those on capability operations, are checked on every call.

#status-table((
  ([Effect rows, `pure`, `panic`, `diverge`, capability-parameterized effects], [Implemented]),
  ([`fails<E>`], [Implemented]),
  ([Declared public rows, inferred private rows], [Implemented]),
  ([Capabilities, host and Sol operations, contracts on operations], [Implemented]),
  ([Wrappers, `authority { result derives_from p }`], [Implemented; revisited with capability interfaces]),
  ([Capability interfaces], [Planned]),
  ([Exact `handle … with` handlers], [Scheduled for removal]),
  ([One effect-row parameter (`panic`, `diverge`, `fails<E>`)], [Implemented]),
  ([Row parameter carrying capability effects], [Planned]),
))

= Failure <failure>

A program can stop doing what it was doing in three different ways, and Sol keeps them apart:

- *Failure* is an expected outcome that the caller can handle: an overdrawn account, a missing key, a rejected request. It is an effect, declared as `fails<E>`.
- *Defects* are bugs: a `panic`, a violated contract or refinement, overflow, division by zero, an exhausted limit. They cannot be handled; the program reports and stops.
- *Absence* is not an error at all. A value that may be missing has type `Option<T>`, an ordinary enum (@option).

== Declaring failure

A function that can fail lists `fails<E>` in its row and returns its real result type. A function may list several error types, `effects { fails<ParseError>, fails<Rejected> }`; there is no wrapper type to unify them. Like `panic` and `diverge`, `fails<E>` needs no capability. A function that can fail is not `pure`.

- *Error types.* `E` is concrete data that can be copied: `Int64`, `Bool`, `Text`, `()`, tuples, and records, enums, distinct and refined types built from those, including instances of generic types such as `Option<Int64>`. It MUST NOT hold a function or a capability or mention a type parameter (`SOL-FAIL-009`), so every error a program can raise has a type known when it is compiled. In practice it is an enum. Two `fails` atoms are the same effect exactly when their error types are the same type.
- *The declared row is the contract.* A function may declare `fails<E>` and never fail; its callers still write `try`.
- *Inference.* The errors of a private function without an `effects` clause are inferred from its body: the types it `fail`s with and those its `try` calls let propagate. Functions that call each other in a cycle are inferred together; a `recover` block inside such a group on a call into it is rejected (`SOL-FAIL-010`) until the callee declares its effects.
- *Where it appears.* Function types (`function(Text) -> Int64 effects { fails<ParseError> }`), capability operations with a body, and trait and implementation methods may declare `fails<E>`. A generic function's effect-row parameter carries it through callbacks. A scalar (`--i64`) entry point may have `panic` and `fails<E>` and no other effects.

== Raising: `fail`

`fail e` ends the current function with the error `e`, whose type MUST be one of the function's declared error types (`SOL-FAIL-004`). It is a statement, like `return` and `panic`, and may appear wherever `return` may, including a `require … else` block. It is not allowed in a contract or refinement predicate (`SOL-PARSE-022`). A test has no row, so `fail` in a test may raise any error type.

== Calling: `try`

Every call to something whose row contains `fails<…>` is written `try f(…)` (`SOL-FAIL-001` when the marker is missing); a call that cannot fail MUST NOT be marked (`SOL-FAIL-002`). The marker makes every place a function can end early visible when reading its body. Without a `recover` block the failure propagates: the caller ends with the same error and MUST itself declare `fails<E>` for it (`SOL-FAIL-003`).

- `try` is written directly before the call, which may be in parentheses, and binds to it alone: `try f(x) == 5` compares the result of `try f(x)`. Anything else after `try` is `SOL-PARSE-027`.
- The operands of the call are evaluated first and are not covered: a call that can fail among them needs its own `try`, and its failure is never taken by the outer call's `recover` block.
- A call in a context that must be pure --- a contract or refinement predicate, a `match` or `recover` guard, a loop clause --- cannot fail at all (`SOL-FAIL-008`).
- A call through a callback whose type has an open effect row (`function(Int64) -> Int64 effects R`) names no error type. Whatever `R` stands for is already in the calling function's row, so the call is written without `try` and a failure passes through it. This is the one place a function can end early without a marker; the call that supplies the failing callback, `try apply(risky, 2)`, is marked as usual.
- When a call fails, its `inout` arguments are left as they were before the call: a failed call has no effect on the caller's values. Effects already performed through capabilities are not undone.

== Recovering: `recover`

`try f(…) recover { arms }` handles the failure. Each arm either produces a value of the call's result type, which becomes the value of the whole expression, or leaves the function with `return`, `fail`, `panic`, `break` or `continue` (`SOL-FAIL-006` otherwise). A block needs at least one arm (`SOL-PARSE-027`). To keep an outcome as data, recover into an ordinary enum of your own; no compiler-known result type is involved.

A call can fail with several unrelated types, so each arm's pattern concerns exactly one of them, chosen by its shape:

#spec-table(
  (1.3fr, 2.2fr),
  ([Pattern], [Concerns]),
  (
    ([`frozen`, `overdrawn(short)`], [The error enum that has that variant.]),
    ([`Rejected { code = c }`], [The error record of that name.]),
    ([`true`, `(left, right)`], [The `Bool` or tuple error type.]),
    ([`AccountError`, `Int64`, `Text`], [A type test: every error of that type.]),
    ([`_`], [The call's only error type; rejected when there are several.]),
  ),
)

- A pattern that fits none of the call's error types, or more than one (a variant name two error enums share, or a name that is a variant of one error type and the name of another), is `SOL-FAIL-007`. A name that is both a variant of an enum and that enum's own name is the variant.
- As in `match`, a bare name never binds the whole value, so an `Int64` or `Text` error can be recognized but its value cannot be read in the arm. Give errors whose value matters an enum or record type.
- Arms are tried in order and may have guards; a guarded arm does not count toward exhaustiveness, and an arm no error can reach is `SOL-MATCH-001`.
- The arms MUST be exhaustive for every error type they mention (`SOL-FAIL-005`); an error type no arm mentions propagates. There is no partial recovery within one type: to recover from one variant of an enum and pass the others on, the other arms re-raise them with `fail`.
- Arms, like the lines of a `fails` block, are separated by a newline or a comma. As in `match`, a line that begins with `(` continues the expression before it, so a tuple pattern after an arm value or a `when` condition needs the comma.

#listing([`bank/accounts.sol`: declaring, raising, stating and propagating failure.], ```sol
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
    frozen when account.frozen
    overdrawn(short) when account.balance < amount
}
{
    if account.frozen { fail AccountError.frozen }
    if account.balance < amount {
        fail AccountError.overdrawn(amount - account.balance)
    }
    account.balance -= amount
    return account.balance
}

/// Takes the same amount out twice; either failure propagates.
public function withdraw_twice(account: inout Account, amount: Int64) -> Int64
effects { fails<AccountError> }
requires { amount > 0 }
{
    try withdraw(account, amount)
    return try withdraw(account, amount)
}

test "a withdrawal lowers the balance" {
    var account = Account { balance = 100, frozen = false }
    try withdraw(account, 30) == 70 && account.balance == 70
}

test "a failed call leaves its inout argument unchanged" {
    var account = Account { balance = 50, frozen = false }
    let short = try withdraw_twice(account, 30) recover {
        overdrawn(short) => short
        frozen => 0
    }
    short == 10 && account.balance == 50
}
```) <failure-listing>

#listing([`bank/main.sol`: recovering. `sol run bank` prints `short` and exits with status 3.], ```sol
module bank.main

use bank.accounts.Account
use bank.accounts.withdraw

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function launch(console: capability Console) -> Int64
effects { console.write<console> }
{
    var account = Account { balance = 20, frozen = false }
    let remaining = try withdraw(account, 50) recover {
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

#listing([Several error types: variant patterns, a type test, and re-raising the rest of an enum.], ```sol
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
    unknown(_) when sku <= 0
    Rejected when count > 100
    out_of_stock(_)
}
{
    if sku <= 0 { fail InventoryError.unknown(sku) }
    if count > 100 { fail Rejected { code = 413 } }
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
        unknown(id) => { fail InventoryError.unknown(id) }
        Rejected => 0
    }
}

test "a large request reserves nothing" try reserve_or_zero(7, 500) == 0
test "an unknown item is passed on" {
    let reserved = try reserve_or_zero(0, 1) recover {
        InventoryError => -1
    }
    reserved == -1
}
```)

== Contracts on failure <failure-contracts>

`ensures` describes normal return only. A `fails { … }` block, after `ensures`, describes failure. Each line is an error pattern, as in the table above, over the error types the function declares, optionally followed by `when condition`:

- Conditions are evaluated on entry, in the state `requires` sees, so they are written without `old(…)`; `result` and `old` are rejected there (`SOL-PARSE-017`). Names the pattern binds are not in scope in the condition, which MUST be pure.
- If the function fails with an error that matches a line with a condition, that condition held on entry.
- If any line's condition held on entry, the function does not return normally.
- A line without `when` says only that the function may fail with that error; it is for failures whose cause is not a fact about the arguments.
- When a `fails` block is present, every error the function fails with MUST match one of its lines. Lines are independent: an error may match several, and every conditioned line it matches must have held.
- A block needs at least one line (`SOL-PARSE-017`). A block on a function that cannot fail, or a line about a type the function does not declare, is `SOL-FAIL-007`.
- Functions and capability operations may have a `fails` block. Trait and implementation methods carry no contract clauses, so they may declare `fails<E>` but have no `fails` block.

*Checking.* On every call the order is: `requires`, then every `when` condition, then the `old(…)` snapshots, then the body. Every condition is evaluated whichever way the call ends, so it MUST be safe to evaluate for every argument `requires` admits; a division by zero in one is a runtime error on entry. On normal return the `ensures` clauses are checked first, then the rule that no condition held. On failure `ensures` is skipped, nothing is written back, and the `fails` lines are checked in order. A violation is a defect, not a failure: it cannot be recovered. It is reported with code `SOL-RUNTIME-FAILS-VIOLATION` and one of three messages:

- `fails contract was not satisfied: the function returned although this condition held on entry`, at the condition;
- `fails contract was not satisfied: the function failed with this error although its condition did not hold on entry`, at the condition;
- `fails contract was not satisfied: the function failed with an error that no line of its fails clause allows`, at the `fail` statement.

The contract view shows the `fails` atoms and the `fails` block, so a reader learns which errors a function produces and exactly when without opening the body.

== Unhandled failure <unhandled>

An entry point may declare `fails<E>`. A failure that reaches the host ends the run with the runtime error `SOL-RUNTIME-UNHANDLED-FAILURE` at the `fail` statement that raised it, with the message `unhandled failure: ` followed by the error value. A test whose expression fails is a failed test, reported with the same location and message. Both back ends render the value identically:

#spec-table(
  (1fr, 2.6fr),
  ([Value], [Rendering]),
  (
    ([`Int64`, `Bool`, `()`], [`42`, `-7`, `true`, `()`]),
    ([`Text`], [In double quotes, with `"`, `\`, newline, carriage return and tab written `\"`, `\\`, `\n`, `\r`, `\t`.]),
    ([Tuple, record], [`(1, "a")`; `Rejected { code = 3, reason = "late" }`, `Empty {}`.]),
    ([Enum value], [`AccountError.frozen`, `AccountError.overdrawn(10)`; type arguments are not shown (`Option.some(3)`).]),
    ([Distinct or refined value], [`Cents(250)`.]),
  ),
)

The whole message is cut off at 191 bytes, as a `panic` message is, so the cut can split a multi-byte character or an escape.

== `Option` <option>

`Option<T>` is an ordinary generic enum in the standard prelude (@prelude), `enum Option<T> { none, some(value: T) }`, constructed as `Option.some(3)` and `Option.none` and matched like any other enum. Its type arguments are inferred like those of any generic constructor (@generics), and an `Option<Int64>` copies like an `Int64`. The host profile's `Arguments.get` and `Configuration.read` return `Option<Text>`.

#listing([`Option` is an ordinary enum.], ```sol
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

- `panic "message"` stops with a message and adds `panic` to the function's row.
- `require condition else { … }` continues when the condition holds; otherwise it runs the block, which MUST NOT complete normally (it ends with `return`, `fail`, `panic`, `break` or `continue`).
- `unreachable` marks a point the author believes cannot be reached; reaching it is a runtime error.

#listing([`require … else` and `panic`.], ```sol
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

#status("SCHEDULED FOR REMOVAL", [The current compiler requires `unreachable because { predicate }`. The predicate is type-checked but never evaluated or proved, so it is an untrustworthy claim; the language keeps plain `unreachable`, which the current compiler does not yet accept.])

== Known gaps

- A capability operation that the host provides, or that is the source of a `handle` block, is recognized by having exactly its one own effect, so it cannot also declare `fails<E>`: `sol run` does not accept it as a host operation (`SOL-RUN-003`) and `handle` does not accept it as a source (`SOL-HANDLER-001`). A handler's provider operation must be pure. Neither the host nor a handler can therefore raise an error.
- A type test names the type without arguments, so two instances of one generic type (`fails<Option<Int64>>, fails<Option<Text>>`) cannot be told apart in a `recover` block and can only propagate together. Give such errors distinct types.

== Not in the first version

A block that recovers from several calls at once; converting a refinement violation at construction into a `fails` error; deriving the effect row from the `fails` block or the reverse.

#status-table((
  ([`fails<E>`, `fail`, `try`, `recover`, `fails { … when … }`, unhandled-failure reporting], [Implemented]),
  ([Inferred errors for private functions], [Implemented]),
  ([`fails<E>` on host-provided and handler-source operations], [Not supported (known gap)]),
  ([Prelude `Option<T>` enum], [Implemented]),
  ([`panic`, `require … else`, runtime errors as defects], [Implemented]),
  ([Plain `unreachable`], [Planned]),
  ([`unreachable because { … }`], [Scheduled for removal]),
))

= Contracts

== Preconditions and postconditions

`requires { … }` lists conditions the caller MUST establish; `ensures { … }` lists conditions the function guarantees on normal return. Conditions are separated by newlines or commas, and each MUST have type `Bool`. Each is resolved on its own in the scope of the signature: parameters and other declarations are visible, the body's locals are not.

In `ensures`, `result` is the returned value, an `inout` parameter has its final value, and `old(e)` is the value of `e` on entry. Each `old(e)` is evaluated once, on entry, after the preconditions have passed. `old` is allowed only in `ensures` and does not nest.

== Contract purity <purity>

A contract condition, a refinement predicate, a `match` guard and a loop specification are _predicates_. A predicate MAY call only functions and capability operations whose rows are empty, and MUST NOT assign, loop, `return`, `panic`, `fail` or `try`. A predicate can still stop with a runtime error, for example overflow; that is reported as the runtime error, not as a false condition.

== Checking

Contracts are always checked at run time, in the interpreter and in WebAssembly, in every run:

+ On entry, the `requires` conditions are evaluated in order. A false one stops the program with a precondition violation at that clause.
+ The `when` conditions of a `fails` block are evaluated (@failure-contracts).
+ The `old(…)` snapshots are taken.
+ On every normal return, the `ensures` conditions are evaluated in order, before `inout` arguments are written back. A false one stops the program with a postcondition violation. Then no `fails` condition may have held.
+ On failure, `ensures` is skipped and the error is checked against the `fails` lines.
+ A refined type's predicate is evaluated at every construction.
+ The same applies around every capability operation, whether its body is Sol code or the host serves it.

There is no mode in which accepted clauses are skipped. The one gap today is loop clauses (@loops), which are accepted but not yet checked.

#status("SCHEDULED FOR REMOVAL", [The interpreter's C interface still has a policy that ignores callable contracts. No command uses it; it will be removed so that "runtime-checked" always means checked.])

== Contracts on abstractions

Capability operations carry `requires`, `ensures` and `fails` today. Trait methods do not; contracts on trait members and on capability-interface operations are planned, so an abstraction has a contract that callers and implementations can work from.

== Loops <loops>

A `while` or `loop` may carry an `invariant { … }` clause, a list of conditions that hold on entry to the loop and after every iteration, followed by a `decreases { e }` clause, an `Int64` measure that is non-negative and strictly smaller after every iteration. A loop that can repeat MUST have `decreases` unless its function declares `diverge`.

#listing([A loop with an invariant and a measure.], ```sol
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

#status("PLANNED", [Both clauses are parsed and type-checked, but neither is checked at run time yet, and recursion needs no measure, so the absence of `diverge` is not yet enforced for recursive functions. Checking both clauses at run time in both back ends, and requiring a measure for recursion, are planned. Until then the contract view reports these clauses as unchecked.])

== Tests <tests>

`test "label" expression` declares a test; the expression, often a block, has type `Bool`. Tests are private, take no parameters, and have their effects inferred. `sol test` runs every test in a package: `true` passes; `false`, a runtime error, a violated contract or an unhandled failure fails. A test has no row to declare errors in, so it may `fail` with, and let propagate, any error type. Tests receive no capabilities.

== Evidence status

Planned. Each clause in the contract view will carry an evidence status: _declared_ (accepted, not checked), _runtime-checked_, _tested_ (exercised by tests that passed), _proved_, or _unknown_. The meaning of "checked" for each kind of clause (precondition, postcondition, refinement, loop clause, `fails` line) will be defined with it. The rule that matters now: an unchecked claim is never presented as checked.

== Planned contract features

- *Quantifiers and aggregates* over lists and maps in contract expressions ("every element satisfies…", sums, counts), with the data layer.
- *Contract-driven testing:* generate inputs that satisfy `requires`, run the function, and check `ensures`, as an evidence tier between hand-written tests and proof.
- *Reports of contracts that say nothing*, such as a postcondition that follows from the result type alone, and of public functions with no postcondition.

None of these has settled syntax.

#status-table((
  ([`requires`, `ensures`, `result`, `old`, purity rules], [Implemented]),
  ([Runtime checking in both back ends, always on], [Implemented]),
  ([Contract-ignoring interpreter policy], [Scheduled for removal]),
  ([Contracts on capability operations], [Implemented]),
  ([Contracts on trait and interface members], [Planned]),
  ([`invariant`, `decreases` accepted and typed], [Implemented]),
  ([Checking `invariant` and `decreases`; measures for recursion], [Planned]),
  ([`test` declarations, `sol test`], [Implemented]),
  ([Evidence status, quantifiers, contract-driven testing], [Planned]),
))

= Modules, packages and identity

== Modules and imports

Every file names its module with `module a.b.c`. A module may span several files of a package; its private declarations are visible in all of them. `use a.b.Name` makes one public declaration of another module visible in the importing file. Imports between modules may be cyclic. There are no wildcard imports, aliases, relative paths or re-exports. A grouped form that imports several declarations of one module in one line is planned; its syntax is not settled.

== Visibility

A declaration is `private` (the default), visible in its own module, or `public`, importable from any module of the package.

== Packages

A directory is a package: every `.sol` file under it, recursively, is compiled together. A single file is also a package. Packages have no manifest yet; dependencies between packages by path are planned, and with them the rules for which package may implement a trait for a type.

== Declaration identity <identity>

Every top-level declaration has a semantic identity, printed as `sem:1:` followed by 32 hexadecimal digits. By default it is derived from the module path, the declaration kind and the name, so moving a declaration to another file or reordering a file does not change it. A public named declaration may instead carry `@stable("token")`; its identity is then derived from the token, so it survives renaming and moving to another module. Tokens are unique within a package.

#listing([A stable identity.], ```sol
module billing

@stable("billing.discount.v1")
public function discount(amount: Int64) -> Int64
effects { pure }
requires { amount >= 0 }
{
    return amount / 10
}
```)

Identities are what the contract tools match declarations by (Chapter 11). Private declarations cannot carry `@stable`, so renaming one is a removal plus an addition. Fields, variants, trait and capability members, and locals have no identity of their own and are matched by name.

== The prelude and the standard library <prelude>

There is one prelude, a Sol source file (module `sol.prelude`) compiled with every package. Its public declarations are visible in every module without `use`, after the module's own declarations and its imports, so a module that declares its own `Option` uses that one. The module name `sol.prelude` is reserved (`SOL-RESOLVE-013`). Today the prelude declares only `Option` (@option). Text operations, `List` and `Map` will be added to it, written in Sol on a small set of compiler intrinsics, together with host capability declarations for what the host provides; until then programs declare the host capabilities they use (@host).

#status-table((
  ([`module`, multi-file modules, single-declaration `use`, import cycles], [Implemented]),
  ([Grouped imports], [Planned]),
  ([`public` and `private`], [Implemented]),
  ([Directory packages], [Implemented]),
  ([Path dependencies between packages], [Planned]),
  ([Semantic identities, `@stable`], [Implemented]),
  ([Prelude written in Sol, providing `Option`], [Implemented]),
  ([Text operations, `List` and `Map` in the prelude], [Planned (data layer)]),
))

= Execution

== The reference interpreter

The checked program is lowered to one typed intermediate representation. The reference interpreter executes it and defines the meaning of every program: where this document and the interpreter disagree, one of them has a bug, and the program corpus is the arbiter. The intermediate representation, the compilation API, the compiler's resource limits, and the analyses behind the checks (such as tracking which capability parameter a value may derive from, and the table of contract obligations) are internal to the compiler and documented with its code.

Execution is bounded. The interpreter limits steps, call depth, the number of live values, text bytes and host calls; `sol run` and `sol test` accept `--max-steps=N` and `--max-depth=N`. Exceeding a limit is a runtime error.

== Entry points <entry>

An application has exactly one entry point, a public function marked `@entry`, with no type parameters and a declared row. Its parameters are capabilities, which the host supplies, and its result is `()` or `Int64`. A `()` result means exit status 0; an `Int64` result from 0 to 255 is the exit status, and any other value is an error rather than a wrapped status. Libraries and test packages need no entry point.

An entry point may instead take one or two `Int64` parameters, return `Int64` and be `pure`. `sol run --i64=A [--i64=B]` calls it with those values and prints the result. This is also the simplest way for a host to call a built WebAssembly module.

== Host profile <host>

`sol run` supplies these capabilities. A program declares them with exactly these operations, names and effects; the host grants each one only if the declaration matches exactly, and checks every grant before any Sol code runs.

#spec-table(
  (1.5fr, 2fr),
  ([Operation], [Behavior]),
  (
    ([`Console.write(value: Text) -> ()` \ `effects { console.write<Self> }`], [Writes the bytes to standard output, with no added newline.]),
    ([`Arguments.count() -> Int64` \ `effects { process.arguments.count<Self> }`], [The number of program arguments given after `--`.]),
    ([`Arguments.get(index: Int64) -> Option<Text>` \ `effects { process.arguments.get<Self> }`], [Argument `index`, counting from 0, or `Option.none`.]),
    ([`Configuration.read(key: Text) -> Option<Text>` \ `effects { configuration.read<Self> }`], [The value given with `--config=KEY=VALUE`, or `Option.none`. The process environment is never consulted.]),
  ),
)

There is no console input, file system, network, clock or randomness in the host profile. A program whose entry point needs other capabilities is hosted by embedding: through the compiler's C interface, or by a WebAssembly host that provides the imports.

```text
sol run [--wasm [-O]] [--diagnostic-format=human|json] [--max-steps=N] [--max-depth=N]
        [--config=KEY=VALUE ...] <file.sol|package> [-- arguments...]
sol run [--wasm [-O]] --i64=VALUE [--i64=VALUE] <file.sol|package>
```

== Runtime errors <runtime-errors>

A defect (@defects) or an exhausted limit stops the run: nothing is caught, unwound into user code or retried. `sol run` prints the error, with its code and `file:line:column`, to standard error and exits with status 1. Codes include precondition, postcondition, `fails` and refinement violations, `panic`, overflow, division by zero, an unmatched case, reaching `unreachable`, and each exhausted limit. A failure that reaches the host is reported the same way (@unhandled).

== WebAssembly

The WebAssembly backend compiles the same typed representation the interpreter executes and mirrors the interpreter construct by construct. It is correct when `sol run --wasm` produces the same standard output, standard error and exit status as `sol run` for every program; the program corpus, the examples and the conformance program check this. The model in brief (the design and module interface are in `docs/wasm-backend.md`):

- *Instances.* Generic functions are monomorphized from the entry point; trait calls are resolved statically.
- *Values.* Every Sol value is one Wasm `i64`: integers and Booleans directly, everything else as a pointer to an immutable heap object (text, records, tuples, enums, function values). Copying a value copies the `i64`.
- *Mutation.* `var` locals are Wasm locals; assigning through a place rebuilds the objects along the path; an `inout` argument is passed through a cell that is written back when the call returns.
- *Memory.* One exported linear memory with a bump allocator. Nothing is freed during an entry call and the heap is reset at the start of each one. Exhausting memory is a runtime error.
- *Contracts* are checked exactly where the interpreter checks them.
- *Failure as an effect.* `fail` records the error in internal globals and returns; after every call that can fail the caller tests them before reading the result or writing back `inout` arguments, and branches to the `recover` arms or to its own failure exit. No Wasm exception handling is used.
- *Runtime errors.* A runtime error stores its code, source span and message in exported globals and traps; the host reads them and reports the same error the interpreter would.
- *Host.* A host-provided capability operation is an import in module `sol` named `Capability.operation`; only reachable operations are imported. `sol run --wasm` serves them with the same host profile and admission checks as the interpreter.
- *Differences.* The step limit is enforced with engine fuel, so a runaway program stops at a different point; the interpreter's value and text limits correspond to the memory limit.

`sol build [-O] <package> -o out.wasm` writes a module; `sol run --wasm` and `sol test --wasm` compile in memory and execute. `-O` runs Binaryen's optimizer without changing behavior. The backend is present in builds configured with `SOL_ENABLE_WASM_BACKEND=ON`. The module interface is not yet a stable interface; stable export names and failure codes are planned with packaging.

== Commands

#spec-table(
  (1.2fr, 2.6fr),
  ([Command], [Purpose]),
  (
    ([`sol check`], [Parse and check a file or package; report diagnostics.]),
    ([`sol run`], [Run the entry point in the interpreter or, with `--wasm`, in WebAssembly.]),
    ([`sol test`], [Run every `test` (`--wasm` for WebAssembly); JSON results with `--diagnostic-format=json`.]),
    ([`sol build`], [Write a WebAssembly module.]),
    ([`sol fmt`], [Format to the canonical form (@canonical).]),
    ([`sol contracts`, `sol diff`, `sol show`, `sol patch`, `sol merge`, `sol merge-file`], [Contract tooling (Chapter 11).]),
    ([`sol inspect`], [Print the checked program as JSON, as a debugging aid (@inspection).]),
    ([`sol effects`], [Print each function's effect row and call sites. Scheduled for removal: effects are part of every signature in `sol contracts`.]),
  ),
)

#status-table((
  ([Reference interpreter, limits], [Implemented]),
  ([`@entry`, capability and `--i64` entry points, exit status], [Implemented]),
  ([Host profile: console, arguments, configuration], [Implemented]),
  ([WebAssembly backend, `sol build`, `--wasm`, `-O`], [Implemented (optional build)]),
  ([Stable module interface], [Planned (packaging)]),
  ([`sol effects`], [Scheduled for removal]),
))

= Contract tooling <tooling>

The contract tools are part of the language's purpose: they let a reader, human or agent, work from contracts, and let a change be proposed, reviewed and merged as a change to declarations. They operate on checked packages, and they match declarations by identity (@identity).

== Targets and fingerprints

A _target_ names one top-level declaration in one of these forms:

- `module::name`, for example `bank.account::withdraw`, optionally preceded by the declaration kind (`function bank.account::withdraw`) to disambiguate;
- `stable:token`, for a declaration with `@stable("token")`;
- `sem:1:` followed by the 32-digit semantic identity.

A declaration's text is its canonical source including the `///` comments directly above it. Its _fingerprint_ is the first 16 hexadecimal digits of the SHA-256 of that text, printed as `fp:…`. Formatting never changes a fingerprint; any other edit does.

== `sol contracts`

`sol contracts <package>` prints the package with every implementation removed: type declarations in full; for every function, capability operation and trait method its documentation, signature, effects (including `fails<E>`), `authority`, `requires`, `ensures` and `fails`; refined types with their predicates. By default it shows public declarations and the private types they mention; `--all` shows everything. `--stats` reports the size of the view against the source and how many public functions state a postcondition or a `fails` block. `--targets` precedes every declaration with a comment giving its target, identity and fingerprint, so a patch can be written without opening bodies:

```text
// function bank.account::withdraw  sem:1:3eabaf7c0d73dc38fa2b0bc8233aa013  base fp:8256822041afb648
```

Showing one declaration together with what it depends on is planned. Doc comments in the contract view are the package's documentation; there is no separate documentation generator.

== `sol diff`

`sol diff <old> <new>` compares two checked packages and reports, for each declaration matched by identity, whether it was added, removed or changed, with one line per facet that differs: signature, name, visibility, attributes, effects added and removed, capability parameters added and removed, `requires` and `ensures` clauses added and removed, type shape (fields, variants, representation, predicate), documentation, tests, and whether the implementation changed. Contract changes are classified for callers:

#spec-table(
  (1.6fr, 1.6fr),
  ([Clauses changed], [Reported as]),
  (
    ([Only `requires` removed or `ensures` added], [guarantees more / demands less (compatible for callers)]),
    ([Only `requires` added or `ensures` removed], [guarantees less / demands more (may break callers)]),
    ([Anything else, including a reworded clause], [changed (unknown)]),
  ),
)

Error types and `fails` lines added and removed are reported as a facet of their own, `failure:`: a change that only removes them is `fails less (compatible for callers)`, one that only adds them is `fails more (may break callers)`, and any other is `changed (unknown)`.

A summary ends the report: public API, effects, authority, contracts and failure (each as compatible, may break callers, unknown), implementation, documentation, tests, and `behavior: unknown (not analyzed)`. Anything the tool cannot decide is reported as unknown, never as compatible.

== `sol show`

`sol show <package> <target>` prints one declaration's full source, body included, preceded by its target, identity and fingerprint. It is the "open the implementation" step, so its use can be counted.

== `sol patch`

`sol patch [--dry-run] <package> <patch-file|->` applies a patch: a plain-text list of operations addressed to declarations. New declarations are literal source between `<<<` and `>>>` lines, not escaped.

```text
sol-patch 1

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

Applying a patch verifies every base fingerprint, splices the operations into the files by declaration span, formats the changed files, and checks the whole patched package. Files are written only if everything succeeds; otherwise nothing is written. The report lists each operation with its old and new fingerprints, the files written, and the contract delta of the change in the format of `sol diff`. `--dry-run` reports without writing. A stale fingerprint, an unknown target or a patched package that does not check rejects the patch (exit status 1); a malformed patch exits with 2. Two patches that touch different declarations do not conflict; a real conflict shows up as a stale fingerprint or a failed check.

== `sol merge` and `sol merge-file`

`sol merge [--dry-run] <base> <ours> <theirs> -o <directory>` merges two changes to a package by declaration. Declarations are matched by identity: a declaration changed on one side is taken from that side, identical changes merge, additions and removals carry over, and a declaration changed differently on both sides, or removed on one side and changed on the other, or added on both sides with different text, is a conflict. `use` lines are merged as a set per file. The merged package is formatted and checked; if it does not check, that is a _semantic conflict_, reported with the declaration each error is in and the side that last changed it. Conflicts are reported in program terms, with each side's contract delta; nothing is written unless the merge is clean.

`sol merge-file <base> <ours> <theirs> [<path>]` is the same merge for one file, parse-only, for use as a git merge driver (`*.sol merge=sol` in `.gitattributes`). Conflicting declarations appear whole between conflict markers. Because it cannot see other files, a package must be checked after every git merge. `docs/merging.md` gives the complete rules.

== Inspection and diagnostics <inspection>

`sol inspect` prints the checked program as JSON: syntax, resolved names, types, effects and contract obligations. It is a debugging aid, not an interface: its shape follows the compiler and may change in any version.

#status("SCHEDULED FOR REMOVAL", [`sol inspect` output currently carries schema versions with documented compatibility rules. The versioning is being dropped.])

Diagnostics have a stable code, a severity, a message and source locations, in human form or as JSON with `--diagnostic-format=json` (Appendix C).

== Limits

- `sol patch` checks the patched package but does not run its tests, so a strengthened contract that the body does not satisfy is accepted and fails only at run time. Running the tests as part of applying is planned.
- Contract clauses are compared as text, so an equivalent rewording is reported as changed (unknown).
- Private declarations cannot carry `@stable`, so renaming one is a removal plus an addition. Members and locals have no identity and are matched by name.
- Two different changes to the same declaration conflict, even when they touch different parts of its body.
- Declaration order within a file and comments outside declarations follow fixed rules rather than being merged.
- Planned after these are in use: structured patch operations that need no new body (rename, add or remove a contract clause, change an effect row), and evidence that behavior is preserved by running old and new versions on generated inputs. Edits anchored inside a function body are not planned; replacing the declaration covers them.

#status-table((
  ([`sol contracts` with `--all`, `--stats`, `--targets`], [Implemented]),
  ([One declaration and its dependencies], [Planned]),
  ([`sol diff`, `sol show`, `sol patch`, `sol merge`, `sol merge-file`], [Implemented]),
  ([Running tests when applying a patch], [Planned]),
  ([`sol inspect` as an unversioned debugging aid], [Implemented; versioning scheduled for removal]),
  ([Diagnostic codes, human and JSON output], [Implemented]),
))

= Later

These are neither designed nor planned for now. Each line says what the item is and what it waits on. Nothing here constrains the current language.

#spec-table(
  (1.3fr, 2.4fr),
  ([Item], [What it is, and what it waits on]),
  (
    ([Text interpolation], [Embedding values in text literals. Waits on text operations; whether `{` in a literal becomes special must be decided before then.]),
    ([Lambda expressions], [Anonymous functions with captured values. Waits on a short design of capture under value semantics, after function values become copyable.]),
    ([`Float64`], [One floating-point type with defined NaN behavior. Waits on the data layer and a real program that needs it.]),
    ([Decimal numbers], [Fixed-scale decimals for money and measurements. Waits on the data layer.]),
    ([`Bytes` and `Byte`], [Immutable byte strings and an 8-bit element type. Waits on the data layer and a host interface that produces bytes.]),
    ([Characters and graphemes], [Unicode scalar and grapheme operations. Waits on text operations.]),
    ([Record invariants], [A predicate over a record's fields, checked at construction, like a refined type. Waits on reading underlying values and the data layer.]),
    ([Or-patterns and range patterns], [Several alternatives in one arm; integer ranges. Waits on demand from real programs.]),
    ([Trait coherence rules], [Which package may implement a trait for a type. Waits on package dependencies.]),
    ([Effect aliases], [One name for a group of effects. Waits on signatures becoming long in real programs.]),
    ([Package capability policy], [Allowing or denying effects per dependency. Waits on package dependencies.]),
    ([Generated inputs from refinements], [Boundary values, shrinking and reproducible seeds for contract-driven testing. Waits on contract-driven testing.]),
    ([Static proof], [Proving contracts for all executions instead of checking them in each. Waits on the contract surface settling; no prover is planned.]),
    ([Structured concurrency], [Concurrent child tasks with a bounded lifetime, and suspension as an effect. Waits on a WebAssembly host that needs asynchrony.]),
    ([Dependency-qualified identities], [Declaration identities that span packages, forks and vendored copies. Waits on package dependencies.]),
    ([Versioned data schemas], [Records with wire-format versions and migrations. Waits on a host boundary that persists or transmits data.]),
    ([Package registry], [Publishing, signing and fetching packages. Waits on package dependencies.]),
    ([Reproducible builds], [Bit-identical outputs from identical inputs, stated as a guarantee. Waits on packaging.]),
    ([WebAssembly Component Model], [Interfaces and worlds as the host boundary. Waits on a stable module interface.]),
    ([Incremental compilation], [Recompiling only what changed. Waits on compile times that need it.]),
    ([Validated deserialization], [Reading external data into typed values. Waits on validating constructors.]),
    ([Memory reclamation], [Freeing memory within one entry call in WebAssembly. Waits on long-running entry calls that need it.]),
    ([Diagnostic repairs], [Machine-applicable repair candidates in diagnostics. Waits on stable diagnostic subjects.]),
    ([Approval policies], [Checks that flag new capabilities or weakened contracts in a change. Waits on use of `sol diff` in review.]),
    ([`sol new`, `sol explain`], [Project scaffolding; explanations of diagnostic codes. Waits on packaging; on a stable code catalog.]),
    ([Language server], [Editor support. Waits on the language settling.]),
    ([Time and randomness], [Clock and entropy capabilities in the host profile. Waits on capability interfaces.]),
    ([Networking], [Network capabilities. Waits on structured concurrency.]),
  ),
)

#set heading(numbering: (..nums) => if nums.pos().len() == 1 { "Appendix " + numbering("A.", ..nums) } else { numbering("A.1", ..nums) })
#counter(heading).update(0)

= Grammar

The grammar of the language described here, as implemented. Forms scheduled for removal are not included. Terminals are in quotes; `NAME` is an identifier, `TEXT` a text literal, `INTEGER` an integer literal, `NL` a newline. In lists, commas and newlines both separate items.

```text
file            := "module" path NL use* declaration*
use             := "use" path NL
path            := NAME ("." NAME)*

declaration     := annotation* visibility? (record | enum | type_decl | trait
                   | implementation | capability | function | test)
annotation      := "@entry" | "@stable" "(" TEXT ")"
visibility      := "public" | "private"

record          := "record" NAME type_params? "{" field_list? "}"
field_list      := field ("," field)* ","?
field           := NAME ":" type
enum            := "enum" NAME type_params? "{" (variant ("," variant)* ","?)? "}"
variant         := NAME ("(" field_list? ")")?
type_decl       := "type" NAME type_params? "="
                   ("distinct" type | "refined" type "where" expression)
type_params     := "<" NAME ("," NAME)* ">"

trait           := "trait" NAME "{" signature* "}"
implementation  := "implementation" NAME "for" type "{" (signature block)* "}"
capability      := "capability" NAME ("derives_from" NAME ":" "capability" NAME)?
                   "{" (signature contract* block?)* "}"

function        := signature authority? contract* block
signature       := "function" NAME fn_params? "(" param_list? ")" "->" type effects
fn_params       := "<" fn_param ("," fn_param)* ">"
fn_param        := NAME (":" NAME)? | "effects" NAME
param_list      := param ("," param)* ","?
param           := NAME ":" mode? type
mode            := "borrow" | "inout"
authority       := "authority" "{" "result" "derives_from" NAME "}"
effects         := "effects" "{" (effect ("," effect)*)? "}"
effect          := "pure" | "panic" | "diverge" | NAME
                 | "fails" "<" type ">"
                 | path "<" (NAME | "Self") ">"
contract        := "requires" "{" condition* "}"
                 | "ensures" "{" condition* "}"
                 | "fails" "{" fails_line+ "}"
fails_line      := pattern ("when" expression)?
condition       := expression
test            := "test" TEXT expression

type            := NAME type_args? | "(" ")" | "(" type ("," type)+ ","? ")"
                 | "capability" NAME
                 | "function" "(" (type ("," type)*)? ")" "->" type
                   ("effects" "{" (effect ("," effect)*)? "}" | "effects" NAME)
type_args       := "<" type ("," type)* ">"

block           := "{" statement* expression? "}"
statement       := "let" NAME (":" type)? "=" expression
                 | "var" NAME (":" type)? "=" expression
                 | place assign_op expression
                 | "return" expression?
                 | if_expr
                 | "while" expression loop_spec block
                 | "loop" loop_spec block
                 | "break" | "continue"
                 | "panic" expression
                 | "require" expression "else" block
                 | "unreachable"
                 | "fail" expression
                 | expression
if_expr         := "if" expression block ("else" (block | if_expr))?
assign_op       := "=" | "+=" | "-=" | "*=" | "/=" | "%="
place           := NAME ("." (NAME | INTEGER))*
loop_spec       := ("invariant" "{" condition* "}")? ("decreases" "{" expression "}")?

expression      := literal | NAME | path | block | "(" expression ")"
                 | "(" expression ("," expression)+ ","? ")"
                 | if_expr
                 | "match" expression "{" arm* "}"
                 | expression "." (NAME | INTEGER)
                 | expression type_args? "(" (argument ("," argument)*)? ")"
                 | NAME type_args? "{" (NAME ("=" expression)?)* "}"
                 | unary_op expression | expression binary_op expression
                 | "old" "(" expression ")" | "result"
                 | "try" call ("recover" "{" arm+ "}")?
call            := expression type_args? "(" (argument ("," argument)*)? ")"
                 | "(" call ")"
argument        := (NAME "=")? expression
arm             := pattern ("if" expression)? "=>" expression
pattern         := "_" | "true" | "false" | NAME
                 | NAME "(" (pattern ("," pattern)*)? ")"
                 | "(" pattern ("," pattern)+ ","? ")"
                 | NAME "{" (NAME ("=" pattern)?)* "}"
literal         := INTEGER | TEXT | "true" | "false" | "(" ")"
unary_op        := "!" | "-"
binary_op       := "||" | "&&" | "==" | "!=" | "<" | "<=" | ">" | ">="
                 | "+" | "-" | "*" | "/" | "%"
```

Notes. Clauses appear in the order `authority`, `effects`, `requires`, `ensures`, `fails`, each at most once; capability operations may carry `requires`, `ensures` and `fails`, trait methods may not. `try` binds to the call alone, so `try f(x) == 5` compares the call's result. The patterns of a `recover` arm or a `fails` line may also be a bare type name (Chapter 7). `result` is valid only in `ensures`, and `old` only in `ensures`. In an expression, `<…>` is read as type arguments only directly after a name or field and only when it closes before `(`, `.` or `{`; otherwise `<` is a comparison. A payloadless variant inside another pattern is written `name()`. As an expression, `if` requires `else`. A zero-arm `match` is valid only on an enum with no variants. A test's expression is usually a block.

= Not part of Sol <not-part>

These features are familiar from other languages or have been proposed for Sol, and are deliberately left out. Each group gives the reason. Re-adding one needs a new decision, not a pull request.

#spec-table(
  (1.5fr, 2.2fr),
  ([Left out], [Why]),
  (
    ([Affine-by-default values, moves of data, deterministic destruction and observable cleanup order, the `Copy` trait, owned and reference-counted parameter modes, resource handles], [Aggregates are immutable values owned by the runtime; a copy is as safe as a move, destruction is unobservable, and copyability is structural. Only capabilities and function values need tracking.]),
    ([Lifetime and region parameters, inferred borrow regions, borrowed views and slices, interior-mutability cells, `Send`/`Share`], [There are no reference values to relate, alias or share; immutable values are always safe to share.]),
    ([Lexical regions and arenas, allocator capabilities, address pinning, `Drop` and `close`, scoped `using` bindings], [Memory belongs to the runtime, and host resources are capabilities; there is nothing for a program to release.]),
    ([`unsafe` blocks and effects, raw pointers, unchecked refinement (`assume_refined`), C FFI and `extern` declarations], [WebAssembly memory is sandboxed and the host import is the only trust boundary; an unchecked refinement would make every refinement untrustworthy.]),
    ([Native back ends (LLVM, Cranelift, C), a Sol VM, runtime profiles (native, embedded), `@repr` and a native ABI, a mid-level IR with explicit drops], [WebAssembly is the only target.]),
    ([Real-time and heap-free profiles, `resources { … }` clauses, cost contracts], [Embedded is not a target, every aggregate allocates, and such claims can be neither met nor checked at run time.]),
    ([Ghost state, lemmas, proof terms, proof modes, solver configuration and proof caches, dependent typing, symbolic execution and model checking as discharge methods, separation logic and atomicity verification, static discharge of refinements], [No prover is planned. Contracts are checked at run time; proof is listed under Later only as a possibility.]),
    ([Integer types other than `Int64`, pointer-sized integers, `BigInt`; units of measure and currency in types; fixed arrays `Array<T, N>`; growable `Vector<T>`; `Stream<T, E>`; lazy and streaming sequence kinds], [No pointers and one 64-bit slot per value; distinct types and a library `Money` give domain safety; immutable `List` covers sequences with one eager model.]),
    ([Associated types, constants and effects; trait objects (`dynamic Trait`); multiple bounds, variance, higher-kinded and const parameters; extension methods; overloading], [None makes a contract shorter or stronger; monomorphization and function values cover dynamic dispatch; one name, one declaration keeps identity and lookup trivial.]),
    ([General algebraic handlers and resumptions; exact capability-backed handlers (once capability interfaces exist)], [The stated use, substituting behavior in tests, is served by passing a different capability.]),
    ([Inline refinements on parameters and fields; refinement by named predicate (`using`); frame clauses (`preserves`); a separate `spec` block for examples and properties], [`requires` states facts about a call and refined types facts about a type; under value semantics the frame is the `inout` parameters and the effect row; tests plus contract-driven generation replace `spec` blocks.]),
    ([Refined, protocol-state and reference patterns], [They need a prover, linear resources, or references.]),
    ([Actors, mailboxes, channels, supervision, race-safety analysis, lock ordering, protocol typestate, transactions, commit-coupled outbox events (`emit`), durable workflows and sagas, timeouts, cancellation and retry], [No shared mutable state and no threads; call-order rules are an enum state plus `requires`; transactions and workflows belong to capabilities and frameworks, not the language.]),
    ([Mandatory declaration ordering; editions], [Identity makes order irrelevant and sorting churns diffs; without an ecosystem an edition is only an extra version axis.]),
    ([`open enum`], [Matters only across separately versioned packages and wire schemas, neither of which exist.]),
    ([Module, package and friend visibility levels; wildcard, relative and aliased imports, re-exports; capability-gated internal access], [Public and private suffice; visibility is not authority.]),
    ([Procedural and typed derives, semantic transforms, build scripts, runtime reflection], [Structural equality and copying cover what derives usually produce; reflection weakens what a signature promises.]),
    ([Intent blocks; a semantic-patch language with prose `preserve` clauses; change-evidence envelopes and attestations; a full serialized semantic IR as a public artifact; `sol check-change`, `sol verify`, `sol audit`, native build targets], [Prose fields are unchecked claims; `sol contracts`, `sol diff` and `sol patch` are the compact projections the purpose needs; process infrastructure is not language.]),
    ([A built-in `Result` type with `ok` and `err`, a compiler-known `Option` with `some` and `none`, the `?` operator, `success =>` and `failure =>` postconditions (all removed)], [Failure is an effect declared in the row, with every early exit marked by `try`, and stated by a `fails` block; absence is the ordinary prelude enum `Option` (Chapter 7).]),
    ([Panic policies (abort, restart, terminate task)], [One behavior: report and stop.]),
    ([Contract-ignoring execution policies], ["Runtime-checked" must always mean checked.]),
  ),
)

== Accepted today, scheduled for removal

The current compiler still accepts these. Programs SHOULD NOT use them; each will be removed as shown.

#spec-table(
  (1.4fr, 2.2fr),
  ([Accepted today], [Replaced by]),
  (
    ([`region name { … }` blocks], [Ordinary blocks.]),
    ([`modify x { … }` blocks], [`var` and `inout`.]),
    ([Uninitialized `var x: T`], [An initialized `var`, using an `if` or `match` expression.]),
    ([`open enum`], [`enum`.]),
    ([`edition` line], [Nothing.]),
    ([`function Type.name(self: Type, …)` declarations], [A dot call on an ordinary function whose first parameter is `self` (planned).]),
    ([Named arguments out of declaration order], [Named arguments in declaration order.]),
    ([`unreachable because { … }`], [`unreachable`.]),
    ([`handle effect<c> with provider { … }`], [Passing a different capability through a capability interface, once interfaces exist.]),
    ([The contract-ignoring interpreter policy], [Contracts always checked.]),
    ([`sol effects`], [`sol contracts`, which shows every row.]),
    ([Versioned `sol inspect` schemas], [`sol inspect` as an unversioned debugging aid.]),
  ),
)

= Diagnostics and conventions

== Diagnostics

Every diagnostic has a code of the form `SOL-AREA-NNN` (for example `SOL-PARSE-001`, `SOL-TYPE-002`, `SOL-EFFECT-005`, `SOL-OWNERSHIP-001`, `SOL-CONTRACT-006`), a severity, a message and one or more source locations. Runtime errors use codes such as `SOL-RUNTIME-REQUIRE-VIOLATION`. With `--diagnostic-format=json` compilation diagnostics are a JSON array:

```json
[{"schema":"sol.diagnostic/1","code":"SOL-TYPE-002","severity":"error",
  "message":"invalid operand types for binary operator",
  "locations":[{"file":"chain.sol","start":{"line":2,"column":56},
                "end":{"line":2,"column":65},"role":"primary"}]}]
```

Failure as an effect has its own family of codes:

#spec-table(
  (1.25fr, 2.6fr),
  ([Code], [Meaning]),
  (
    ([`SOL-FAIL-001`], [A call that can fail is not marked with `try`.]),
    ([`SOL-FAIL-002`], [`try` on a call that cannot fail.]),
    ([`SOL-FAIL-003`], [An error propagates out of a function that does not declare it.]),
    ([`SOL-FAIL-004`], [`fail` with a type the function does not declare.]),
    ([`SOL-FAIL-005`], [`recover` arms are not exhaustive for an error type they mention.]),
    ([`SOL-FAIL-006`], [A `recover` arm neither yields the call's result type nor leaves.]),
    ([`SOL-FAIL-007`], [An error pattern fits none, or more than one, of the error types; a `fails` block on something that cannot fail.]),
    ([`SOL-FAIL-008`], [A call that can fail where the code must be pure.]),
    ([`SOL-FAIL-009`], [A type that cannot be an error type.]),
    ([`SOL-FAIL-010`], [`recover` on a call whose errors are still being inferred.]),
    ([`SOL-PARSE-027`], [`try` not directly before a call; `recover` without arms.]),
    ([`SOL-RESOLVE-013`], [A module named `sol.prelude`.]),
    ([`SOL-RUNTIME-FAILS-VIOLATION`], [A `fails` block was violated (runtime).]),
    ([`SOL-RUNTIME-UNHANDLED-FAILURE`], [A failure reached the host (runtime).]),
  ),
)

A mistake is reported once: a function whose body misuses failure is not also reported at its callers. `SOL-FAIL-001`, `-002`, `-003` and `-008` are decided when every function's errors are known, so they follow a file's other type errors, in source order among themselves.

`sol run` with JSON output prints one `sol.run-result` object (outcome, exit status, base64 console output, diagnostic); `sol test` prints one `sol.test-results` object (each test's label, status and diagnostic, and totals). Load and usage failures use `sol.cli-error`.

== Exit status

#spec-table(
  (1fr, 2.6fr),
  ([Status], [Meaning]),
  (
    ([0], [Success. For `sol run`, the entry point returned `()` or 0; other results from 1 to 255 are returned as is.]),
    ([1], [The input does not check, a test failed, a runtime error occurred, a patch was rejected, or a merge has conflicts.]),
    ([2], [Invalid usage: unknown option, missing operand, or a malformed patch file.]),
  ),
)

An entry point that returns 1 or 2 overlaps with the driver's own statuses; the diagnostic, or the JSON outcome, distinguishes them.

== Naming conventions

Types, capabilities and traits use `UpperCamelCase`. Functions, parameters, fields, variants, modules and effect names use `snake_case`. Test labels are sentences. `@stable` tokens are dotted lowercase names ending in a version, `billing.discount.v1`.

#v(1em)
#align(center)[#text(size: 8pt, fill: blue)[End of Design Specification v0.3]]
