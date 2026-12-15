# Design: `for` over `Bytes`, and list slicing

Status: accepted by the owner on 2026-12-15, decisions 1 to 6 as
recommended, and implemented; the specification (`docs/specification.typ`,
`for` loops, Bytes, Lists and the prelude) is the reference. Since this was
written the resolver's hash table became a `Map`, so its `hash` loop is gone,
and a literal header such as `for 0 in bytes` is a parse error
(`BONE-PARSE-030`) rather than `BONE-MATCH-004`.

## 1. Summary

- `for byte in bytes { … }` visits the bytes of a `Bytes` value in order,
  each an `Int64` from 0 to 255. The quantifiers (`all`, `any`, `count`,
  `sum`) take `Bytes` as a source too. There is no indexed form, for bytes or
  for lists; a loop that needs positions keeps going over
  `0 .. length(bytes)`. `for` over `Text` stays rejected.
- `slice(list, start, end)` is a new prelude function: the elements from
  `start` up to, not including, `end`. It has the name, argument order and
  precondition of `slice` on bytes (`0 <= start <= end <= length`), and a
  violation is `BONE-RUNTIME-REQUIRE-VIOLATION` at the call. There is no
  slicing syntax.
- A slice copies, in both back ends, in time proportional to its length. The
  elements themselves are shared, not copied. The result is a fresh list that
  nothing else holds, so appending to it is in place; no list ever refers
  into another, so in-place update and reclamation do not change.
- `slice` on lists is written in Bone in the prelude, like `get` and `map`.
  `for` over bytes is one more case in the type checker and in each back
  end's loop lowering (about 60 lines of C). No new syntax, IR node,
  diagnostic code or runtime routine.

**The problem.** The self-hosted front end (`compiler/`) and the examples
work on `Bytes` throughout, and `compiler/README.md` lists the gap: "`Bytes`
cannot be iterated with `for`; hashing and comparing bytes use index loops."
An index loop over bytes names the position three times
(`for index in 0 .. length(bytes) { … bytes[index] … }`), or, as a `while`,
needs a counter, a step and a `decreases` clause that a `for` gets for free.
Lists have no slicing at all, so dropping the last element of a list or
skipping the first is a hand-written copy loop.

## 2. Evidence

Counted in `compiler/`, `examples/` and `src/prelude.bone` at `0babefd0`.

**Loops over bytes that use only the byte, never its position: 8.**

| Site | Shape |
| --- | --- |
| `compiler/resolver.bone:108` (`hash`) | whole value, `for index in 0 .. length(bytes)` |
| `src/prelude.bone:441` (`ascii_upper`) | whole value, `for index in 0 .. length(bytes)` |
| `examples/word_count/count.bone:36` (`count`) | whole value, `while` with counter and `decreases` |
| `compiler/resolver.bone:380` (`valid_identity`) | a span, `for at in span.start + 1 .. span.end - 1` |
| `compiler/lexer.bone:581` (hex digits) | a span, `for at in start + 2 .. end` |
| `compiler/lexer.bone:689` (`utf8_length`) | a span of at most 3 bytes |
| `examples/json/read.bone:68` (`location`) | a prefix, `for index in 0 .. offset` |
| `src/prelude.bone:707` (`code_point_at`) | a span of at most 3 bytes |

The three test programs that print bytes in hexadecimal
(`tests/programs/bytes_literals_and_index`, `bytes_leb128`,
`bit_operations`) have the same loop; one uses only the byte.

**Loops over bytes that need the position as well: 3.**
`examples/json/write.bone:86` (slices the text between escapes),
`examples/json/read.bone:166` (`at + index` for the error position) and
`compiler/main.bone:13` (steps over `\r\n` by position). These stay index
loops under this design.

**Hand-written list slices: 5.** Two drop the last element:

```bone
// compiler/load.bone:298
var shorter: List<Text> = []
for index in 0 .. length(kept) - 1 { shorter += [kept[index]] }
kept = shorter

// compiler/resolver.bone:589
var shorter: List<Span> = []
for index in 0 .. length(module_path) - 1 { shorter += [module_path[index]] }
module_path = shorter
```

Three skip the first element: `compiler/check.bone:28` (the arguments after
the flag), `compiler/resolve_bodies.bone:447` (the alternatives after the
first), and `compiler/resolver.bone:634`, which builds the rest of a module
path by hand next to an `else` branch that does the same over the whole path
with `map`:

```bone
var rest: List<Text> = []
for index in 1 .. length(module_path) {
    rest += [slice(text, module_path[index].start, module_path[index].end)]
}
module_name = join(rest, ".")
```

**A manual counter beside a `for`: 3** (`compiler/load.bone:98`,
`compiler/format.bone:585`, `compiler/resolver.bone:431`). These ask for an
indexed `for`; see decision 2.

**After.** The whole-value loops lose their index:

```bone
function hash(name: Text) -> Int64 effects { pure } {
    var value = 0
    for byte in to_bytes(name) { value = (value * 31 + byte) % bucket_count() }
    return value
}
```

`count` in `examples/word_count` loses `index`, the step and the `decreases`
clause:

```bone
for byte in bytes {
    if byte == 0x0A { lines += 1 }
    if is_space(byte) {
        in_word = false
    } else if !in_word {
        in_word = true
        words += 1
    }
}
```

A span check becomes a quantifier over a slice, which is what it says:

```bone
// compiler/resolver.bone, valid_identity
return all byte in slice(bytes, span.start + 1, span.end - 1) {
    byte is 'a' ..= 'z' | 'A' ..= 'Z' | '0' ..= '9' | '.' | '_' | '-' | ':' | '/'
}
```

The list sites become one line each:

```bone
kept = slice(kept, 0, length(kept) - 1)
module_path = slice(module_path, 0, length(module_path) - 1)
for path in slice(arguments, 1, length(arguments)) { … }
for alternative in slice(alternatives, 1, length(alternatives)) { … }
```

and the two branches of `resolve_import` share one `join(map(…), ".")`
over `if target >= 0 { slice(module_path, 1, length(module_path)) } else
{ module_path }`.

One more site needs nothing new: `names_ordered`
(`compiler/format.bone:539`) compares two spans of the source byte by byte,
which bytes ordering already does:
`slice(source, left.start, left.end) <= slice(source, right.start, right.end)`.

## 3. Decisions for the owner

1. **Does `for` go over `Bytes`, and what does it yield?** Recommendation:
   yes. `for byte in bytes` binds each byte as an `Int64` from 0 to 255, in
   order, under every rule of `for` over a list: the source is evaluated
   once, the binding is immutable, the pattern must be irrefutable
   (`_` or a name, since an `Int64` has no other irrefutable pattern), and the
   loop needs no `decreases`. The quantifiers take `Bytes` too, since they
   take the same sources as `for`: `count byte in bytes { byte == '\n' }`.
   This is what `bytes[i]` already returns, and what the
   termination argument of `for` already covers (a finite value fixed on
   entry). Alternatives: keep index loops (status quo, eight sites above);
   yield one-byte `Bytes` values (allocates per byte, and every caller
   compares with `[0x0A]` instead of `'\n'`); or iterate through a
   conversion, `for byte in bytes_list(bytes)` returning `List<Int64>` (eight
   bytes of memory per byte, and a copy per loop).

2. **Is there an indexed form, `for (i, b) in bytes`?** Recommendation: no,
   for bytes or for lists. The `for` rule decided on 2026-12-14 is that the
   source's type decides what the pattern matches, never the header's shape;
   `for (i, x) in xs` already means "destructure each pair of a list of
   pairs". An indexed header would make the same header mean two things
   depending on the element type. Positions are written as today,
   `for i in 0 .. length(bytes)`, and the three sites that need them
   (section 2) read fine that way. `for` over `Text` stays rejected: a text
   has bytes, scalars and graphemes, and `to_bytes(text)` (constant time) or
   `code_points(text)` says which. Alternatives: an indexed header for every
   source (breaks the 2026-12-14 rule); a prelude
   `indexed(xs) -> List<(Int64, T)>` that `for (i, x) in indexed(xs)`
   destructures (no rule change, but builds a list of tuples per loop;
   listed under Not now, with the three counter sites as its evidence); or
   `for byte in text` over bytes (hides the choice of unit).

3. **List slicing: a prelude function or syntax?** Recommendation: a prelude
   function, `slice(list, start, end) -> List<T>`, a third overload of
   `slice` beside `Text` and `Bytes` (the prelude's one-name rule picks it by
   the first argument's type, as it does for `length` and `get`). Its
   `@stable` identity is `bone.prelude.slice.list`. Alternatives: syntax
   `xs[a .. b]`, which turns `..` into an expression form in index position
   (today `..` exists only in `for`, quantifier and pattern headers and "is
   not a value"), would be wanted for texts and bytes too, and costs parser,
   checker, formatter and both back ends for no gain in what a program can
   say; or `take`, `drop` and `rest` functions (three names where one
   covers all five sites).

4. **Bounds: fail, `requires`, or clamp?** Recommendation: `requires
   { start >= 0 && start <= end && end <= length(list) }`, exactly the
   precondition of `slice` on bytes, with `ensures { length(result) == end -
   start }`. A violation is `BONE-RUNTIME-REQUIRE-VIOLATION` located at the
   call, by the rule for prelude preconditions, and the domain is in the
   signature where `bone contracts` and a reader see it. Alternatives: clamp
   out-of-range bounds, as Python does (a wrong bound gives a short list
   instead of a report, and differs from `xs[i]`, text and bytes); return
   `Option<List<T>>` (every one of the five sites knows its bounds are
   valid and would unwrap); or a dedicated runtime error such as
   `BONE-RUNTIME-INDEX-OUT-OF-RANGE` at the call (hides the domain from the
   signature, which decision 5 of the bytes-and-text design already chose
   against).

5. **Does a slice copy or share, and is it an intrinsic?** Recommendation:
   it copies, and it is written in Bone:

   ```bone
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
   ```

   The copy is of the list's slots only. An element is shared with the
   source as any value read out of a variable is (one reference more in
   WebAssembly, the same value in the interpreter), so slicing a
   `List<List<Int64>>` costs `end - start` slots, not the inner lists. The
   result is held by nothing else, so `part += …` and `part[i] = …` on it
   are in place, and writing to it never touches the source. Text and bytes
   slices already copy, so all three agree. No list ever points into
   another, so the in-place rule (count one means unshared) and reclamation
   (freeing a list releases its elements) are unchanged, and a small slice
   never keeps a large list alive. Written in Bone, it needs no code in
   either back end; it is charged as Bone in the interpreter. If a program
   shows it hot, it can become an intrinsic later without changing its
   contract or identity. Alternatives: views that share the source's slots
   (a new list representation in both back ends with an offset into a
   parent, every list routine and the module interface learning it,
   copy-on-write for views, and a view retaining its whole parent, which is
   the memory-reclamation problem this avoids); or an intrinsic copy now
   (one `memcpy` and a retain loop per back end, about 80 lines, for a
   function no program yet runs hot).

6. **Anything alongside?** Recommendation: one commit that uses the two
   features at the sites of section 2 where they read better: the three
   whole-value byte loops, `valid_identity`, `location` in `examples/json`,
   the five list sites, and `names_ordered` with bytes ordering on slices.
   It leaves the lexer's short span loops and `code_point_at` as index
   loops, since `for … in slice(…)` there would allocate on the lexer's
   path for no gain in clarity, and leaves the three loops that need
   positions. It deletes the line about `Bytes` and `for` from
   `compiler/README.md`. Alternatives: change nothing outside the compiler
   (the features then land without a user), or rewrite every site including
   the hot lexer loops.

## 4. Proposed specification text

**`for` loops** (`== `for` loops <for>`): a fourth bullet after the list
bullet,

````typst
- `for byte in bytes { … }` visits the bytes of a `Bytes` value (@bytes) in order, each an `Int64` from 0 to 255.
````

and in the paragraph on headers, "For a list it is the element, for bytes
the byte, an `Int64`, for a range the `Int64`, and for a map the entry …".
"Any other source after `in` --- an integer, a text, …" is unchanged.

*Why a `for` loop cannot run forever*: "What is iterated is a finite value:
a list, bytes, a map, or a range between two `Int64` values", and "the
length of the list, bytes or map".

**Quantifiers**: "The source `s` is a list, bytes, a map (named `(k, v)`, …)
or a range `a .. b`".

**Bytes** (`== Bytes <bytes>`): replace "`Bytes` cannot be the source of a
`for` (`BONE-TYPE-037`); loop over `0 .. length(bytes)`." with

````typst
`for byte in bytes { … }` and the quantifiers visit the bytes in order, each an `Int64` (@for). There is no indexed form: a loop that needs positions goes over `0 .. length(bytes)`.
````

**Text**: "There is no `for` over a text; iterate `to_bytes(text)` for its
bytes, `code_points(text)` for its scalar values, or the offsets from `0`
with `next_boundary`."

**Lists** (`== Lists <lists>`): a bullet after `get` and `length`,

````typst
- `slice(xs, start, end)` is a new list of the elements of `xs` from position `start` up to, not including, `end`. It requires `0 <= start <= end <= length(xs)`, as `slice` on bytes does, and takes time in proportion to `end - start`; the result shares nothing with `xs` that a change to either could reach (@collection-values). There is no slicing syntax.
````

**Prelude** (`== The prelude and the standard library <prelude>`): "the list
functions `map`, `filter`, `fold`, `sort_by` and `slice`"; in *One name,
several declarations*, "`slice` for `Text`, `Bytes` and `List<T>`, and
`find` and `find_from` for `Text` and `Bytes`"; and the function of decision
5 in the prelude listing after `get` on lists.

**Status rows.** "`for` over lists, bytes, maps and ranges; `..`; `break`
and `continue` in `for`"; the lists row gains `slice`. Each decision is
recorded with "Decided by the owner on <date>".

**Diagnostics table.** `BONE-TYPE-037`: "A `for` or quantifier source that
is not a list, bytes, map or range; …".

**Budgets.** No change: each iteration of a `for` or quantifier already
counts one step, and `slice` on a list is Bone.

`docs/data-layer.md` (the `Bytes` bullets and the `for` bullets) and the
`for` bullet of `docs/wasm-backend.md` change to match.

## 5. Diagnostics

No new code. The message of `BONE-TYPE-037` for a source of another type
becomes "a 'for' loop goes through a list, bytes, a map or a range 'a .. b',
but this value has type T" (and "a quantifier goes through …"). For `Text`
it adds "; go through to_bytes(text) or code_points(text)".

What a wrong header over bytes gives is what it gives over a
`List<Int64>` today: `for (a, b) in bytes` is `BONE-MATCH-001`, a literal
header `for 0 in bytes` is `BONE-MATCH-004`, and assigning to `byte` in the
body is `BONE-TYPE-025`.

`slice` on lists is an ordinary call: an argument of the wrong type is the
usual call error, a first argument that is none of text, bytes or list is
`BONE-TYPE-034` with its existing message, and bounds out of range are
`BONE-RUNTIME-REQUIRE-VIOLATION` at the call.

## 6. Back ends

**`for` over bytes.**

- *Checker* (`src/typecheck.c`, the iteration typing): a source of type
  `Bytes` gives the element type `Int64`, beside the list and map cases.
- *IR*: no change; the iteration node already carries its source, and each
  back end tells the case by the source's type, as it tells a list from a
  map.
- *Interpreter* (the `BONE_IR_EXPR_ITERATION` case): a bytes source is
  read from its shared `BoneInterpreterText`; each element is the `Int64`
  of one byte, read as unsigned. One step per iteration, as for lists.
- *WebAssembly* (`lower_iteration` in `src/wasm_emit_body.c`): a third
  branch beside list and map. The limit is the length word at offset 0 of
  the `[length: i64][bytes…]` object, the position is compared unsigned as
  for a list, and the element is `i64.load8_u` at `source + position`
  with offset 8. Unsigned matters: byte `0xFF` is 255, never -1. The source
  is borrowed, or held when the body can assign to where it came from, as
  for a list. So `for b in out { out += [b] }` visits the old bytes, the
  first append copies once (the loop holds the old object) and the rest are
  in place.
- *Reclamation*: nothing new. The loop holds at most one reference to the
  source for its duration and binds no heap value per element.

**`slice` on lists.** No back-end code. In WebAssembly, `part += [list[i]]`
retains each element and grows `part` by doubling, so the copy is amortized
linear; when the caller drops the slice, the release of its elements is
ordinary. The prelude precondition is evaluated in the caller's frame, as
for every prelude `requires`.

## 7. Tests

**Program corpus** (`tests/programs/`, interpreter and Wasm):

- `for_bytes`: the sum of a bytes value; an empty one visits nothing;
  `to_bytes("é")` visits 0xC3 then 0xA9; `[0xff]` visits 255; `_` header;
  `break`, `continue` and `return` in the body; a nested loop over a
  `List<Bytes>`; the source evaluated once (`for b in out { out += [b] }`
  doubles `out`, and `out` before the loop is unchanged); the loop in a
  function without `diverge` or `decreases`.
- `quantifier_bytes`: `all`, `any`, `count` and `sum` over bytes, including
  over an empty value and in an `ensures` clause.
- `for_rejected`: the new message for `over_text`; `pair_over_bytes`
  (`BONE-MATCH-001`); `literal_over_bytes` (`BONE-MATCH-004`).
- `list_slice`: the whole list, an empty slice at 0 and at the end, a middle
  slice; a slice of a `List<List<Int64>>` whose result is then changed,
  leaving the source equal to before; appending to a slice; `xs = slice(xs,
  0, length(xs) - 1)` in a loop down to empty; `slice` on text, bytes and a
  list in one function; `slice` in an `ensures` clause.
- `list_slice_contract`: `start` of -1, `start > end` and `end` past the
  length each stop with `BONE-RUNTIME-REQUIRE-VIOLATION` at the call, in
  both back ends.

**C unit tests.** `tests/typecheck_tests.c`: the `BYTES_REJECT` line that
expects `BONE-TYPE-037` for `for x in b { }` is deleted; the corpus covers
the accepted form. No other unit test: there is no new pass or IR.

**Slow suites.** After commit 3, `compiler_front_end` and `compiler_resolver`
still agree with the C compiler on every file; `examples/word_count`,
`examples/json` and `examples/lexer` keep their outputs.

## 8. Commits

Each commit with its tests, its documentation, and the fast suite green in
the default and the Wasm build.

| Commit | Area | Change | Lines |
| --- | --- | --- | --- |
| 1 | `src/typecheck.c`, `src/interpreter.c`, `src/wasm_emit_body.c`, spec, `docs/data-layer.md`, `docs/wasm-backend.md`, tests | `for` and quantifiers over `Bytes`; the `BONE-TYPE-037` message | 60 |
| 2 | `src/prelude.bone`, spec (Lists, prelude listing, overloads, status), `docs/data-layer.md`, tests | `slice` on lists, in Bone | 15 |
| 3 | `compiler/`, `examples/word_count`, `examples/json`, `src/prelude.bone` (`ascii_upper`), the prelude listing in the spec, `compiler/README.md` | Use both at the sites of decision 6; no change in behavior | -40 |

## 9. Not now

- **An indexed `for`** or a prelude `indexed(xs)`: three sites keep a
  counter beside a `for`. Waits on more of them, and on a form that does not
  build a list of tuples.
- **List views** that share the source's slots, and going over part of a
  list or bytes without a copy. Waits on a program where the copy shows in a
  profile. The specification's Later row for list patterns already waits on
  such a view.
- **Slicing syntax**, `xs[a .. b]` or `xs[a..]`.
- **`for` over `Text`**, by scalar or by grapheme.
- **Removing the last element in place** (`xs = slice(xs, 0, length(xs) - 1)`
  copies). The two sites run on short paths.
- **`first`, `last` and `rest` helpers**, and negative indices counting from
  the end.
