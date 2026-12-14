# Data layer

**Status: design and syntax agreed with the owner. Not implemented yet.**
This is step 7 of the roadmap: enough text and collection support to write
small real programs, and contracts that can talk about that data.

## Principles

- Everything here is data under value semantics: immutable values, copied
  freely, compared with `==`. "Changing" a list or map in a `var` builds a new
  value and stores it, like changing a record field.
- No new kind of thing in the type system. `List` and `Map` are generic types
  in the standard prelude, visible without `use`, like `Option`. The compiler
  knows them only where syntax needs it (literals, indexing, `for`).
- Operations that cannot be written in Sol are a small set of intrinsics
  implemented once in the interpreter and once in the Wasm backend. Everything
  else in the library is ordinary Sol on top of them.
- A loop over a collection or a range terminates by construction, so it needs
  no `decreases`.
- Out-of-range indexing is a defect, like integer overflow: it stops the
  program and cannot be recovered. Lookups that may legitimately miss return
  `Option`.

## Text

```sol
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
- Not in this step: slicing, searching, splitting, interpolation, bytes.

## `List<T>`

```sol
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
- `T` is any data type. Under the generics rule, a list cannot hold
  capabilities.

## `Map<K, V>`

```sol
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

## Iteration

```sol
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

- `for x in list`, `for (k, v) in map`, and `for i in a .. b` (from `a` up to
  but not including `b`). The loop variable is a fresh immutable binding each
  time round.
- The collection or range is evaluated once, before the first iteration;
  changing the variable it came from inside the loop does not affect the loop.
- `break` and `continue` work as in `while`. A `for` loop needs no `decreases`
  and does not make its function `diverge`.
- `a .. b` is only a part of `for` and of the quantifiers below; it is not a
  value.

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

## Contracts over data

```sol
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

## Distinct and refined values

```sol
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

## Function values

A function value that is not bound to a capability is data: it may be copied,
called any number of times, and stored. A bound capability operation
(`console.write` taken as a value) stays move-only, because it carries
authority.

## Not in this step

Slices and substrings, text search and splitting, interpolation, bytes, sets,
sorting and other library algorithms (they can be written in Sol once this is
in), closures, methods called with a dot, floating point.
