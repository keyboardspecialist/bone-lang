# Data layer

**Status: implemented**, in the interpreter and the WebAssembly back end
(`bone run`, `bone run --wasm`, `bone run --wasm -O` give the same output on the
whole program corpus). The design below was agreed with the owner before
implementation; paragraphs marked *Settled* record the rules the
implementation fixed where the design was silent, or the detail in which it
differs from what the design says. This is step 7 of the roadmap: enough text
and collection support to write small real programs, and contracts that can
talk about that data. [wasm-backend.md](wasm-backend.md) describes how the
Wasm back end represents and updates the new values.

## Principles

- Everything here is data under value semantics: immutable values, copied
  freely, compared with `==`. "Changing" a list or map in a `var` builds a new
  value and stores it, like changing a record field.
- No new kind of thing in the type system. `List` and `Map` are generic types
  in the standard prelude, visible without `use`, like `Option`. The compiler
  knows them only where syntax needs it (literals, indexing, `for`).
- Operations that cannot be written in Bone are a small set of intrinsics
  implemented once in the interpreter and once in the Wasm backend. Everything
  else in the library is ordinary Bone on top of them.
- A loop over a collection or a range terminates by construction, so it needs
  no `decreases`.
- Out-of-range indexing is a defect, like integer overflow: it stops the
  program and cannot be recovered. Lookups that may legitimately miss return
  `Option`.

*Settled.* "Builds a new value" describes what a program can observe, not what
the machine does: both back ends update a list, map or text in place when no
other holder can see the change, so element assignment and appending to a
`var` cost amortized constant time (see "Implementation notes" below).

*Settled.* The prelude (`src/prelude.bone`, compiled into every program)
declares the built-in types and functions as ordinary Bone declarations marked
`@intrinsic("name")`, without a body. `List<T>`, `Map<K, V>`, `length` (text,
list, map), `to_text`, `to_int`, `get` on a map and `remove` are intrinsics;
`get` on a list and `keys` are written in Bone. `@intrinsic` is placed before a
type or function declaration (`BONE-PARSE-028` otherwise) and is allowed only
in the prelude (`BONE-RESOLVE-014`). Intrinsic functions are otherwise ordinary
calls: their contracts are checked, and a call counts toward the call depth.
Operators and syntax (`+`, `+=`, text ordering, literals, indexing, `for`,
quantifiers) are handled by the compiler directly.

*Settled.* The prelude declares `length` three times (text, list, map) and
`get` twice (list, map); a call chooses the declaration by the type of its
first argument (`BONE-TYPE-034` when none applies). Only the prelude may
declare a name more than once. A module's own declaration of the same name, a
function or a local variable, shadows all of them. A prelude function that is
an intrinsic or is declared more than once cannot be used as a value
(`BONE-TYPE-034`: it can only be called), and a generic function, in the
prelude or not, cannot either (`BONE-TYPE-020`: call it, or wrap the call in a
function with concrete types).

*Settled.* `bone contracts` shows nothing of the prelude: it lists the
package's own declarations only. The prelude is the same for every program
and is documented in the specification instead.

## Text

```bone
let greeting = "hello, " + name            // concatenation
let size = length(greeting)                // number of characters
let label = to_text(count)                 // Int64 to Text
let parsed = to_int(input)                 // Text to Option<Int64>
if name < other { … }                      // ordering, by code point
```

- `+` joins two texts. `<`, `<=`, `>`, `>=` order texts by Unicode code point.
- `length(text)` counts Unicode scalar values, not bytes.
- `to_text(n)` formats an `Int64` in decimal. `to_int(text)` accepts an
  optional leading `-` and decimal digits and returns `none` for anything else
  or for a value outside `Int64`.
- Not in this step: interpolation. Byte offsets, slicing, searching,
  splitting, characters and `Bytes` came later; see "Bytes and text
  operations" below.

*Settled.* `text += more` appends to a text in a `var` or `inout` place (a
variable, a field, a list element, a map value), like `+=` on a number.
Building a text piece by piece with `+=` on a variable takes time in
proportion to the bytes added; `text = text + more` builds a new text each
time.

*Settled: invalid UTF-8.* Text is UTF-8, and every operation is defined on
bytes, so text from the host that is not valid UTF-8 behaves the same in both
back ends and nothing validates it: `==` and the ordering operators compare
bytes (for valid UTF-8 that is code point order), `length` counts the bytes
that are not continuation bytes (`10xxxxxx`), which for valid UTF-8 is the
number of scalar values, and `+` joins bytes.

*Settled.* `to_int` accepts an optional `-` followed by one or more ASCII
digits and nothing else: no `+`, no spaces, no `_`. `to_int("-")` and
`to_int("")` are `none`.

## Bytes and text operations

Designed in [design/bytes-and-text.md](design/bytes-and-text.md) and approved
by the owner on 2026-12-14; the specification (Text) states the rules.

- Positions in a text are byte offsets. `byte_length` is constant time;
  `is_boundary(text, offset)` tells whether an offset is 0, the end, or the
  offset of a byte that does not continue a character.
- `slice(text, start, end)` copies the bytes between two boundaries;
  `find`, `find_from`, `matches_at`, `contains`, `starts_with` and `ends_with`
  search by bytes, and a match must start and end on boundaries.
- `split`, `join`, `trim`, `replace` and `next_boundary` are Bone in the
  prelude, on top of the search functions.
- `to_text_base(value, base)` and `to_int_base(text, base)` convert in bases
  2 to 36. `pad_start(text, width, fill)` pads on the left and
  `ascii_upper(text)` turns `a`–`z` into `A`–`Z`, so
  `pad_start(ascii_upper(to_text_base(233, 16)), 4, "0")` is `"00E9"`.
- `min`, `max`, `abs` and `clamp` on `Int64` are Bone in the prelude; `abs`
  of the least `Int64` overflows, as its negation does.
- The bit operations `bit_and`, `bit_or`, `bit_xor`, `bit_not`,
  `shift_left`, `shift_right` (arithmetic) and `shift_right_logical` are
  intrinsics on the 64-bit pattern: they never overflow, and a shift amount
  outside 0 to 63 violates their `requires`. Each is one Wasm instruction.
- A runtime error in the prelude's own code, such as a violated `requires`
  of a prelude function (`slice` outside the text, a base of 37) or the
  overflow of `abs`, stops the program at the program's call that entered
  the prelude, not at a line of the prelude.
- `Bytes` is an immutable byte string in the prelude. A list literal where
  `Bytes` is expected is a bytes literal, `let header: Bytes = [0x00, 0x61]`;
  `bytes[i]` is the byte as an `Int64` and is not a place; `length`, `get`,
  `+`, `+=`, `==` and bytewise ordering work as for text. A byte outside 0 to
  255 is `BONE-TYPE-041` when it is a constant and
  `BONE-RUNTIME-BYTE-OUT-OF-RANGE` otherwise. Both back ends store bytes as
  they store text, so `+=` is amortized the same way.
- `slice`, `find` and `find_from` work on bytes without boundary conditions;
  `to_bytes(text)` is constant time, and `to_text(bytes)` is `some` only for
  well-formed UTF-8. `code_point_at`, `code_points` and `code_point_text` are
  Bone in the prelude, on top of `to_bytes` and `to_text`.
- `bytes += [a, b]` appends in WebAssembly without building the literal: each
  element is checked, then the bytes are written after the old ones. The
  interpreter builds the literal and appends it, with the same result.
- `for byte in bytes` and the quantifiers visit the bytes in order, each an
  `Int64` from 0 to 255; there is no indexed form. Designed in
  [design/bytes-iteration-and-list-slicing.md](design/bytes-iteration-and-list-slicing.md)
  and decided by the owner on 2026-12-15.

*Settled.* `is_boundary` is an intrinsic, not Bone: it needs the byte at an
offset, and the commit that adds it comes before `Bytes`. `code_point_at` and
`code_points` need the bytes of a character, so they came with `Bytes`.

*Settled.* A list literal is not given the type `Bytes` by an overloaded
call: `to_text([0xff])` picks a declaration by the type of `[0xff]`, a
`List<Int64>`, and finds none (`BONE-TYPE-034`). Name the bytes first, `let
invalid: Bytes = [0xff]`.

*Settled.* In a text that is not valid UTF-8, `trim` keeps a space that
directly precedes a continuation byte, so that what it returns starts on a
boundary and `slice` is never given an offset inside a character.

*Settled.* A collection literal beside an operand of `+`, `==` or `!=` that
is not a literal takes that operand's type, so `bytes + [0x0a]` and
`bytes == [0x61]` are bytes literals. Before, the literal was typed on its
own, which already gave the same result for lists.

*Settled.* A bytes literal checks each element right after evaluating it,
so the first element out of range is the one reported, in both back ends.

## `List<T>`

```bone
let empty: List<Int64> = []
var scores = [70, 85, 90]
scores += [100]                            // append; also scores + other
let first = scores[0]                      // defect if out of range
scores[1] = 88                             // replace one element
let maybe = get(scores, 9)                 // Option<Int64>
let count = length(scores)
```

- `[a, b, c]` is a list literal; `[]` takes its element type from context, as
  generic constructors already do.
- `+` concatenates lists; `+=` appends to a `var`.
- `xs[i]` reads an element and is a place, so `xs[i] = v` and `xs[i] += 1`
  work on a `var` or `inout` list. An index outside `0 .. length(xs) - 1` is a
  defect.
- `get(xs, i)` returns `Option<T>`; `length(xs)` returns the element count.
- `slice(xs, start, end)` is a new list of the elements from `start` up to,
  not including, `end`. It requires `0 <= start <= end <= length(xs)`, as
  `slice` on bytes does, so a bound out of range is
  `BONE-RUNTIME-REQUIRE-VIOLATION` at the call. It is Bone in the prelude and
  copies the slots, in time proportional to `end - start`; the elements are
  shared as any value read from a variable is, and appending to the result is
  in place. There is no slicing syntax. Decided by the owner on 2026-12-15
  ([design/bytes-iteration-and-list-slicing.md](design/bytes-iteration-and-list-slicing.md)).
- `T` is any data type. Under the generics rule, a list cannot hold
  capabilities.

*Settled: literal typing.* `[]` (and `[:]` for maps) needs an expected type: a
declared variable type (`let xs: List<Int64> = []`), a parameter, a return
type, the other operand of `+` or `==`, or an assignment target; otherwise it
is `BONE-TYPE-035`. A non-empty literal takes its element type from the
expected type, or else from the first element whose type can be told on its
own, so `[[], [1]]`, `[Option.none, Option.some(a)]` and `[[:], ["q": 1]]`
work, while `[[], []]` and `[Option.none, Option.none]` need an expected type.
Every element must have that type (`BONE-TYPE-035`). A literal that mixes
elements and `key: value` entries is `BONE-PARSE-029`, and a list or map type
used as a record (`List<Int64> {}`, or in a record pattern) is `BONE-TYPE-038`.
`bone fmt` gives a literal that spans several lines a trailing comma.

*Settled.* `T` cannot be a function type either: a list, like every type
argument, holds data only (`BONE-TYPE-032`). Lists are compared with `==` and
`!=`: equal when they have the same length and equal elements in order. There
are no ordering operators on lists.

*Settled: places.* Places nest: `grid[r][c] = v`, `record.items[i].count += 1`
and `xs[i].field = v` work when the root of the place is a `var` or an `inout`
parameter; otherwise the assignment is `BONE-TYPE-025`. The `[` of an index
must be on the same line as what it indexes; at the start of a line `[`
begins a list literal.

*Settled: evaluation order.* In `p = e`, the index expressions of `p` are
evaluated first, left to right, then `e`, and only then is the place checked
(index bounds, map keys) and written. In `p op= e` the indexes are evaluated,
the place is read (with its bounds check), then `e` is evaluated, then the
place is written (checked again). `p op= e` means `p = p op e` with `p` read
before `e` runs: if `e` itself changes `p`, the result is still the old `p`
combined with `e`.

*Settled.* An element of a list or map cannot be passed as an `inout` or a
`borrow` argument (`BONE-OWNERSHIP-004`); pass the whole collection, or assign
the element afterwards.

*Settled: runtime failure.* Reading or writing an index outside
`0 .. length(xs) - 1`, negative indexes included, stops the program with
`BONE-RUNTIME-INDEX-OUT-OF-RANGE` and the message
`index N is out of range for a list of length M`, located at the `xs[i]`
expression. It cannot be recovered.

## `Map<K, V>`

```bone
let empty: Map<Text, Int64> = [:]
var stock = ["apple": 3, "pear": 0]
stock["plum"] = 7                          // insert or replace
let pears = stock["pear"]                  // defect if the key is absent
let maybe = get(stock, "fig")              // Option<Int64>
stock = remove(stock, "pear")
let kinds = length(stock)
```

- `[k: v, …]` is a map literal and `[:]` the empty map.
- Keys are compared with `==`. A map remembers insertion order, and iteration
  follows it, so the same program always visits entries in the same order.
- `m[k]` reads a value and is a place for insert-or-replace; reading an absent
  key is a defect. `get(m, k)` returns `Option<V>`.
- `remove(m, k)` returns the map without that key; `length(m)` the entry count;
  `keys(m)` a `List<K>` in insertion order.

*Settled: order.* Replacing the value of a key keeps the key's position;
`remove` keeps the order of the remaining entries (and returns the same map
when the key is absent); inserting a key that was removed puts it at the end.
A key written twice in a literal keeps the position of its first occurrence
and the value of its last: `["k": 1, "j": 2, "k": 3]` is `["k": 3, "j": 2]`.

*Settled: equality.* `m1 == m2` holds when both maps have the same keys with
equal values; insertion order does not matter for equality, although it
matters for iteration. There is no `+` on maps.

*Settled: keys and lookup.* `K` and `V` are data, as for lists. Any data type
can be a key: `Int64`, `Text`, records, enums, tuples, lists, maps. Maps are
hashed (decided by the owner on 2026-12-15): looking a key up, inserting one
and replacing a value take expected constant time in both back ends; `remove`
takes time linear in the number of entries, as it builds the map without the
key with the others in order. The hash is never observable: it agrees with
`==` and iteration follows insertion order.

*Representation.* A map keeps its entries, key then value, in insertion order,
as before, and next to them an index: a hash table of entry positions with
linear probing. Each back end hashes a key structurally from its type, so
that equal keys hash alike: integers and Booleans by value, text and bytes
over their bytes, records, tuples and enum values (tag first) by their parts,
lists by length and elements, and maps by the sum of their keys' hashes,
which does not depend on order. The index is built on the first lookup in a
map that lacks one (a map built by the host or by entry arguments, a copy, a
map that `remove` returned), at most a quarter full, and an insertion adds to
it until it would be more than half full; then it is dropped and the next
lookup builds it twice as large. Map equality looks each key of one map up in
the other's index. The interpreter's index is in `src/interpreter_data.c`; the
Wasm layout is in [wasm-backend.md](wasm-backend.md), "Text, lists and maps".

*Settled: places.* `m[k] = v` inserts or replaces when the root of the place is
a `var` or `inout` parameter. A compound assignment or a deeper place
(`m[k] += 1`, `m[k].field = v`, `m[k][i] = v`) needs the key to be present.
Reading or updating an absent key stops the program with
`BONE-RUNTIME-KEY-NOT-FOUND` and the message `the map has no entry for this
key`, located at the `m[k]` expression.

## Iteration

```bone
for score in scores {
    total += score
}

for (name, count) in stock {
    …
}

for index in 0 .. length(scores) {
    …
}
```

- `for x in list`, `for byte in bytes` (each byte an `Int64` from 0 to 255),
  `for (k, v) in map`, and `for i in a .. b` (from `a` up to but not
  including `b`). The loop variable is a fresh immutable binding each
  time round.
- The collection or range is evaluated once, before the first iteration;
  changing the variable it came from inside the loop does not affect the loop.
- `break` and `continue` work as in `while`. A `for` loop needs no `decreases`
  and does not make its function `diverge`.
- `a .. b` is only a part of `for` and of the quantifiers below; it is not a
  value.

*Settled: patterns.* The header is a pattern that matches every element
(`BONE-MATCH-004` otherwise): a name, `_`, a tuple pattern whose parts are
any patterns, or a variant with its payload. A map entry is the pair
`(key, value)`, so a map is named by a tuple pattern of two parts
(`BONE-TYPE-037` otherwise); a list of pairs is destructured by the same
spelling, `for (name, count) in pairs`. `_` stands for a part that is not
needed: `for _ in 0 .. 3`, `for (key, _) in m`. Assigning to a name the
header binds is `BONE-TYPE-025`. A malformed header, or a record pattern at
its top, is `BONE-PARSE-030`.

*Settled.* What follows `in` must be a list, bytes, a map or a range: a `for`
loop over text, a tuple, an `Option`, a function or a capability is
`BONE-TYPE-037`; for text the message suggests `to_bytes(text)` or
`code_points(text)`. Both bounds of a range are evaluated once, before the first
iteration, and a range with `a >= b` is empty.

*Settled.* `break` and `continue` must each be the last statement of their
block, as in `while`; `return`, `fail` and `try` work inside the body. The body
is a block of type `()`: a body that ends in a value is `BONE-TYPE-002`. `for`
is a statement, so it cannot appear in a contract or a refinement predicate
(written directly in a clause it is `BONE-PARSE-011`, inside a block in a
predicate `BONE-PARSE-022` or `BONE-CONTRACT-002`).

*Settled: `..`.* `a .. b` is accepted only in a `for` header and a quantifier
header; anywhere else (`let r = 0 .. 3`) it is `BONE-PARSE-011`. `..` binds
more loosely than every other operator, so both bounds are full expressions:
`0 .. length(xs) - 1`.

*Settled: contextual words.* `in`, `all`, `any`, `count` and `sum` are not
reserved. They have their meaning only in these positions (`for x in`,
`all x in`, `all (k, v) in`, …) and are ordinary identifiers elsewhere, so a
variable may be named `count` or `sum`.

### Why a `for` loop cannot run forever

A `for` loop is exempt from `decreases` only because its form guarantees that
it ends. The guarantee rests on these rules, and the compiler must enforce
every one of them:

- What is iterated is a finite value: a list, a map, or a range between two
  `Int64` values. There is no other source; in particular a `for` loop cannot
  iterate a function, a capability, or anything produced step by step.
- It is evaluated exactly once, before the first iteration. Nothing the body
  does — assigning to the variable it came from, appending to it, calling a
  function — can add to what remains to be visited.
- The loop variable is an immutable binding. The body cannot assign to it, so
  it cannot move a range backward or revisit an element.
- The number of iterations is therefore fixed on entry: the length of the
  list or map, or `b - a` for a range when `a < b`, otherwise zero.

What the body itself does is tracked as it is everywhere else: a `while` loop
inside it still needs `decreases` or `diverge`, and a call to a function that
may not terminate still requires `diverge`. So a function whose only loops are
`for` loops, and that calls nothing that diverges, terminates, and its effect
row may say so. If a later feature would break one of the rules above (an
iterator protocol, say), it does not get the exemption.

*Settled.* All four rules are enforced (see the rules under "Iteration"
above). The last paragraph is only as strong as the rest of the language,
though: recursion still needs no measure, so a function without `diverge` is
not yet guaranteed to terminate (roadmap, C2). That gap predates the data
layer.

## Contracts over data

```bone
function sorted(xs: List<Int64>) -> Bool effects { pure } {
    return all i in 1 .. length(xs) { xs[i - 1] <= xs[i] }
}

function insert(xs: List<Int64>, x: Int64) -> List<Int64>
effects { pure }
requires { sorted(xs) }
ensures {
    sorted(result)
    length(result) == length(xs) + 1
    any y in result { y == x }
}
```

- `all x in xs { condition }` and `any x in xs { condition }` are Boolean
  expressions over a list, a map (`all (k, v) in m { … }`) or a range. They
  are pure and may be used in ordinary code as well as in contracts.
- `count x in xs { condition }` gives the number of elements for which the
  condition holds, and `sum x in xs { expression }` adds an `Int64` expression
  over them (overflow is a defect, as elsewhere).
- They are evaluated at run time like every other contract.

*Settled: empty sources and short-circuit.* Over an empty source `all` is
`true`, `any` is `false`, and `count` and `sum` are 0. `all` and `any` stop at
the first element that decides them, which is visible through defects: in
`any x in xs { x == 1 || 10 / x > 0 }` an element 0 after a 1 is never divided
by. `count` and `sum` visit every element, in order. `sum` overflow is
`BONE-RUNTIME-INTEGER-OVERFLOW`.

*Settled: the body is pure.* The body of a quantifier is one expression held
to the rules of a contract predicate: no effects, no assignment, no `var`, no
`return`, `fail`, `panic`, loops or `break`, no call that takes an `inout`
argument and no call that can fail (`BONE-PARSE-022`, `BONE-EFFECT-010`,
`BONE-CONTRACT-002`, `BONE-FAIL-008`). It may read the enclosing variables.
Quantifiers may be used in ordinary code and in `requires`, `ensures`,
`fails … when` and refinement predicates.

*Settled: `old(...)`.* `old(...)` is taken once, on entry, so it cannot read
a name the contract binds outside it, such as a quantifier's
(`BONE-CONTRACT-003`): write `old(xs)[i]`, not `old(xs[i])`.

## Distinct and refined values

```bone
type Cents = refined Int64 where self >= 0 fails MoneyError.negative

let price = Cents(250)                     // a defect if the predicate fails
let checked = try Cents(input) recover {   // input from outside: recoverable
    negative => Cents(0)
}
let raw = price.value                      // the underlying Int64
```

- `.value` reads the underlying value of a distinct or refined type.
- A refined type may name an error with `fails`. Constructing it with `try`
  then fails with that error instead of stopping the program, and the
  enclosing function declares `fails<E>` or recovers. Without `try`, or for a
  refined type that names no error, a failed predicate stays a defect.

*Settled: `.value`.* `.value` is read-only: it is not a place, so
`copy.value = 5` and `copy.value.x = 3` are `BONE-TYPE-025` (build a new value
with the constructor instead). On a type that is neither distinct nor refined
it is `BONE-TYPE-021`. It works in generic code (`Tagged<T>`), and a distinct
type over a distinct type needs `.value.value` to reach the innermost value.

*Settled: `fails`.* The error after `fails` is an expression of any concrete
data type that may use `self` (`fails OrderError.bad_quantity(self)`,
`fails "bad code: " + self`); its type is the error type `E`. It must be pure
(`BONE-CONTRACT-002`), cannot fail (`BONE-FAIL-008`), cannot hold a function or
capability (`BONE-FAIL-009`), and cannot be a bare type name (`BONE-TYPE-033`);
`old` and `result` are not available in it. A type has at most one `fails`, and
only a refined type has one: `fails` on a distinct type is a parse error.
`try Type(x)` on a type without `fails` is `BONE-FAIL-002`, like `try` on any
call that cannot fail.

## Function values

A function value that is not bound to a capability is data: it may be copied,
called any number of times, and stored. A bound capability operation
(`console.write` taken as a value) stays move-only, because it carries
authority.

*Settled: what is still excluded.* A function value may be stored in records,
tuples and enum payloads, but a function type is not data for the generics
rule, so it cannot be a type argument: no `List<function(…) -> …>`, no
`Option` of a function, no generic record holding one (`BONE-TYPE-032`).
Function values cannot be compared (`BONE-TYPE-027`). Prelude intrinsics,
overloaded prelude functions and generic functions are not values (see
Principles). Closures, lambda expressions and partial application are not
part of this step.

## Budgets

*Settled.* The interpreter's step, value and text budgets apply to the new
values. A list or map storage counts one value node; building or copying one
counts one node and one step per item; a map lookup counts one step per key
it compares (usually one, as the map is hashed); each iteration of a `for`
loop or quantifier counts one step plus its body. Reading any value out of a variable counts one node: values share
their parts instead of being copied (specification, "Representation and
in-place update"), and `==` counts one step per pair of parts it compares
below the two values. For text, `a + b` counts the bytes of its result
against the text budget, and `+=` counts the bytes it adds, plus those it
copies when the text is shared (the whole result when the right-hand side
itself assigns to the target). The Wasm back end has no step or text budget,
unchanged: it has the call-depth limit and the memory limit
([feature-status.md](feature-status.md), "Differences").

## Diagnostics

*Settled.* New compile-time codes: `BONE-PARSE-028` (`@intrinsic` placement),
`BONE-PARSE-029` (a literal mixing elements and `key: value` entries),
`BONE-PARSE-030` (a malformed `for` or quantifier header), `BONE-RESOLVE-014`
(`@intrinsic` outside the prelude), `BONE-TYPE-034` (a prelude function used as
a value, or no prelude overload for the first argument's type), `BONE-TYPE-035`
(collection literal typing), `BONE-TYPE-036` (indexing), `BONE-TYPE-037` (`for`
and quantifier typing), `BONE-TYPE-038` (a list or map used as a record). New
runtime codes: `BONE-RUNTIME-INDEX-OUT-OF-RANGE` and
`BONE-RUNTIME-KEY-NOT-FOUND`.

## Not in this step

Slices and substrings, text search and splitting, interpolation, bytes, sets,
sorting and other library algorithms (they can be written in Bone once this is
in), closures, methods called with a dot, floating point.

## Implementation notes and known gaps

**Performance guarantee.** A loop that appends to a list, text or map in a
`var`, or assigns to its elements, takes time linear in the number of
operations (amortized constant per operation), in both back ends, with the
exceptions listed below. Copying a list or map value is cheap in the
interpreter and in Wasm (the storage is shared and reference-counted in
both); a shared collection is copied once, shallowly, the first
time a `var` that holds it is written, and never observably shared.
[wasm-backend.md](wasm-backend.md), "In-place update", explains the Wasm
mechanism and why it cannot be observed.

**Measured** (macOS x86-64, Debug build of the compiler; time and peak
resident memory):

| Program | Interpreter | Wasm | Wasm `-O` |
| --- | --- | --- | --- |
| build a 200,000-element `List<Int64>` with `+=`, then rewrite every element by index twice | 1.87 s / 23 MB | 0.15 s / 28 MB | 0.17 s / 30 MB |
| 4,000 `Int64` keys inserted and each value updated, plus 1,000 `Text` keys | 0.29 s / 8 MB | 0.18 s / 17 MB | 0.23 s / 19 MB |
| `map_hashed_many_entries` with 200,000: 200,000 `Int64` keys and 50,000 `Text` keys inserted, read, overwritten and iterated, 20 removes, maps compared that were built in reverse order | 3.9 s / 94 MB | 0.27 s / 52 MB | 0.39 s / 59 MB |
| 400,000 text `+=` building 2.2 MB | 0.92 s / 19 MB | 0.15 s / 25 MB | 0.16 s / 27 MB |

The list case is linear (400,000 elements: 3.5 s in the interpreter, 0.18 s
in Wasm). The map rows were measured before maps were hashed, except the last;
with linear lookup the last program took 42 s in the interpreter and 2.6 s in
Wasm at 20,000 (Release build; 0.15 s and 0.06 s now), and did not finish
at 200,000. The corpus cases
`list_large_build_and_update`, `map_large_build_and_update`,
`map_hashed_many_entries` and `text_large_build` time out or exceed the Wasm
memory limit if this regresses.

**Known gaps.**

- An `inout` argument is copied when the callee first writes it, in each
  call, in both back ends, when the call can fail (a failed call leaves it as
  it was), when the argument is part of a variable (`inout order.items`), or
  when the callee's contract takes `old(...)` of it. A call that cannot fail,
  given a whole variable, writes in place.
- Wasm: memory freed during an entry call is reused but never returned to the
  host; a WebAssembly memory does not shrink.
- A refinement predicate that constructs a value of its own type is rejected
  by the Wasm back end (`BONE-WASM-001`); the interpreter reports the call-depth
  limit at run time.
- Nesting `for`, `while` and quantifiers about 20 deep makes compilation very
  slow (already so for `while`).
- A chain of more than about 250 `+` terms exceeds the compiler's semantic
  traversal limit (`BONE-RESOLVE-004`), as for other operators.
- A `(` at the start of a line continues the previous expression as a call
  (pre-existing), and the `[` of an index must be on the same line as what it
  indexes.
