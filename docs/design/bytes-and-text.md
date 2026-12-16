# Design: Bytes and Text operations

Status: draft for the owner's approval. No compiler code depends on it yet.

## 1. Summary

- Add `Bytes`, an immutable byte string with O(1) `length` and indexing, built with list-literal syntax (`[0x00, 0x61]`) and amortized `+=`. There is no `Byte` or `Char` type: a byte and a code point are `Int64`.
- Text positions are **byte offsets**. `byte_length` is O(1); `slice`, search and character access take byte offsets, and an offset inside a character is a precondition violation. `length(text)` keeps counting scalars in O(n).
- `to_bytes(text)` is O(1) (the two types share a representation); `to_text(bytes)` validates UTF-8 and returns `Option<Text>`, like `to_int`.
- Hexadecimal integer literals (`0x7f`) and `to_text_base`/`to_int_base` cover what a compiler needs for opcodes, LEB128 tests and escapes.
- Nine new intrinsics; everything else (`split`, `join`, `trim`, `replace`, `code_points`, ...) is ordinary Bone in the prelude.

**What self-hosting and real tools need from it.** A Bone lexer written in Bone must scan the source in time linear in its size: it needs O(1) access to the byte at a position, which `Text` cannot give today (`length` is O(n), there is no indexing). It needs token text out of the source (`slice`) and keyword lookup (`match` on `Text` literal patterns, which exists). A Wasm back end in Bone must produce a binary: it needs a byte string it can append to in amortized constant time per byte, hex literals for opcodes, and a host that writes bytes (out of scope here; see section 6). Tools (formatters, `diff`-like utilities, a JSON reader) need search, split, join, trim and replace. The recommended lexer path is:

```bone
let source = to_bytes(text)                 // O(1), shares the bytes
while position < length(source) ... source[position] ...       // O(1) per byte
let lexeme = slice(text, start, position)   // O(position - start)
```

Every token boundary in a Bone source sits on an ASCII byte or the end of the text, so the `slice` offsets are always character boundaries.

## 2. Proposed specification text

The following replaces the last paragraph of `== Text <text>` ("Slices and substrings ... are not in this version") and adds a section after it. The rows of the status tables, the Later table and the diagnostics table change as given at the end.

````typst
*Positions in a text are byte offsets.* `byte_length(text)` is the number of bytes in the UTF-8 encoding, and every function below that takes or returns a position counts it in bytes from 0. An offset `p` is a _boundary_ of `text` when `0 <= p <= byte_length(text)` and `p` is 0, `p` is `byte_length(text)`, or the byte at `p` is not a continuation byte (`10xxxxxx`). The _character_ at a boundary `p < byte_length(text)` is the bytes from `p` up to the next boundary. Every definition is on the bytes, so a text that is not valid UTF-8 behaves identically in both back ends; for valid UTF-8 a boundary is exactly a position between two Unicode scalar values, and a character is one scalar value.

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
    ([`trim(text) -> Text`], [`text` without the spaces, tabs, line feeds and carriage returns at either end. Other whitespace is kept.]),
    ([`replace(text, old, new) -> Text`], [`text` with each non-overlapping occurrence of `old`, found from left to right as by `find_from`, replaced by `new`. Requires a non-empty `old`.]),
    ([`code_point_at(text, offset) -> Int64`], [The scalar value the character at `offset` encodes, or 65533 (U+FFFD) when its bytes are not the shortest UTF-8 encoding of a scalar value. Requires a boundary before the end.]),
    ([`next_boundary(text, offset) -> Int64`], [The offset after the character at `offset`. Requires a boundary before the end.]),
    ([`code_points(text) -> List<Int64>`], [`code_point_at` of every character, in order. Its length is `length(text)`.]),
    ([`code_point_text(value) -> Text`], [The text of the one scalar value `value`. Requires `0 <= value <= 0x10FFFF` and `value` outside `0xD800 .. 0xDFFF`.]),
    ([`to_text_base(value, base) -> Text` \ `to_int_base(text, base) -> Option<Int64>`], [`value` in base 2 to 36 with digits `0`–`9`, `a`–`z` and a leading `-` when negative; and its inverse, which accepts either case of letter, rejects a `+`, a prefix, `_` and an empty digit string, and is `Option.none` outside `Int64`. Both require `2 <= base <= 36`.]),
  ),
)

There is no `Char` type: a character is a `Text`, and a code point an `Int64`. There is no `for` over a text; iterate `code_points(text)`, or the offsets from `0` with `next_boundary`.

`length(text)` counts characters and takes time in proportion to the bytes. A program that walks a text by position uses `byte_length` and byte offsets, which are constant time to compare and to step over ASCII.

*Preconditions of the prelude.* A violated `requires` of a prelude function stops the program with `BONE-RUNTIME-REQUIRE-VIOLATION` located at the call that entered the prelude, not at the clause, since the clause is not in the program's source. No prelude function written in Bone violates another prelude function's precondition, so a violation is always the program's.

== Bytes <bytes>

`Bytes` is an immutable sequence of bytes. It is a type of the prelude, like `List`, and is not generic. A byte is an `Int64` from 0 to 255; there is no `Byte` type.

- A list literal where `Bytes` is expected is a bytes literal: `let header: Bytes = [0x00, 0x61, 0x73, 0x6d]`. `[]` is the empty bytes. Every element MUST be an `Int64`; an element that is a constant outside 0 to 255 is `BONE-TYPE-041`, and any other element outside that range stops the program with `BONE-RUNTIME-BYTE-OUT-OF-RANGE` and the message `N is not a byte (0 to 255)`, located at the element.
- `bytes[i]` is the byte at position `i` as an `Int64`, in constant time. An index outside `0 .. length(bytes) - 1` stops with `BONE-RUNTIME-INDEX-OUT-OF-RANGE` and the message `index N is out of range for bytes of length M`. `bytes[i]` is not a place: assigning to it is `BONE-TYPE-025`.
- `length(bytes)` is the number of bytes, in constant time; `get(bytes, i)` is `Option.some` of the byte or `Option.none`.
- `a + b` joins two byte strings. `p += e` appends to bytes held in a place (@mutation), in amortized constant time per byte added, under the same rules as text (@collection-values). `p += [e1, e2]` appends the elements without building the literal first, checking each as above.
- `slice(bytes, start, end)` and `find_from(bytes, needle, start)` and `find(bytes, needle)` are as for text without the boundary conditions; `slice` requires `0 <= start <= end <= length(bytes)`.
- `==` and `!=` compare the bytes; `<`, `<=`, `>` and `>=` order them bytewise, the shorter first when one is a prefix of the other.
- `to_bytes(text) -> Bytes` is the UTF-8 encoding of the text, in constant time. `to_text(bytes) -> Option<Text>` is `Option.some` of the text when the bytes are well-formed UTF-8 (shortest encodings of scalar values, no surrogates, nothing above U+10FFFF), and `Option.none` otherwise; it takes time in proportion to the bytes. So `to_text(to_bytes(t))` is `Option.some(t)` for every valid `t`, and `Option.none` for a text from the host that is not valid UTF-8.

`Bytes` cannot be the source of a `for` (`BONE-TYPE-037`); loop over `0 .. length(bytes)`. There are no bytes patterns. A bytes value is written, in diagnostics and as a program argument (@entry), as a literal of two-digit hexadecimal bytes, `[0x00, 0x61]`.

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
    words && length(out) == 8 && out[1] == 0x61 && to_text([0xff]) == Option.none
}
```)
````

**Lexical rules**, one new bullet after *Integer literals*:

````typst
- *Hexadecimal literals* are `0x` followed by one or more digits `0`–`9`, `a`–`f`, `A`–`F`, with `_` between digits: `0x7f`, `0xFFFF_FFFF`. The value MUST fit in `Int64`, with the same allowance for `-` before the smallest value as a decimal literal. `0x` with no digit, a digit outside the base, or `_` not between digits is `BONE-LEX-004`. A hexadecimal literal is an `Int64` literal everywhere, including patterns; `bone fmt` keeps its spelling.
````

**Budgets** (`== The reference interpreter`), appended to the data-layer paragraph:

````typst
`Bytes` counts against the text budget as texts do: building, joining, slicing and appending count the bytes of the result or the bytes added, and copying a shared one counts its bytes. `to_bytes` counts nothing beyond the call. A search counts one step for each position at which it compares the needle; `to_text` of bytes counts one step per 64 bytes it validates; `split`, `join`, `trim`, `replace` and `code_points` are Bone and are charged as Bone. In WebAssembly the same operations are bounded by fuel and memory.
````

**Wasm chapter**, *Values*: "everything else as a pointer to a heap object (text, bytes, records, ...)", with a sentence: "Bytes have the representation of text, `[length: i64][bytes…]`, so `to_bytes` returns its argument."

**Status rows.** Replace "Text slicing, searching, splitting, characters, bytes — Later" with "Text byte offsets, slicing, searching, splitting, characters; `Bytes`; hexadecimal literals — Implemented". Delete the Later rows "Text slicing, searching and splitting", "`Bytes` and `Byte`", and reword "Characters and graphemes" to "Graphemes: user-perceived characters. Code points exist (@text); waits on a program that needs them."

**Diagnostics table** (texts, lists, maps):

| Code | Meaning |
| --- | --- |
| `BONE-LEX-004` | A malformed hexadecimal literal. |
| `BONE-TYPE-041` | An element of a bytes literal, or of `p += [...]` on bytes, that is not an `Int64`, or a constant outside 0 to 255. |
| `BONE-TYPE-036` | Also: indexing bytes by something other than an `Int64`. |
| `BONE-RUNTIME-BYTE-OUT-OF-RANGE` | A byte outside 0 to 255 in a bytes literal or append (runtime). |

**Prelude additions** (excerpt; the rest follows the same pattern):

```bone
/// An immutable sequence of bytes: `[0x00, 0x61]`, `bytes[index]`, `a + b`.
@intrinsic("bytes")
public type Bytes

@intrinsic("text.byte_length")
public function byte_length(text: Text) -> Int64 effects { pure } ensures { result >= 0 }

@stable("bone.prelude.slice.text")
@intrinsic("text.slice")
public function slice(text: Text, start: Int64, end: Int64) -> Text
effects { pure }
requires { start <= end && is_boundary(text, start) && is_boundary(text, end) }
ensures { byte_length(result) == end - start }

@stable("bone.prelude.to_text.bytes")
@intrinsic("bytes.to_text")
public function to_text(bytes: Bytes) -> Option<Text> effects { pure }

@intrinsic("text.to_bytes")
public function to_bytes(text: Text) -> Bytes
effects { pure }
ensures { length(result) == byte_length(text) }
```

The nine intrinsics: `bytes` (type), `text.byte_length`, `text.slice`, `text.find_from`, `text.matches_at`, `text.to_bytes`, `bytes.length`, `bytes.slice`, `bytes.find_from`, `bytes.to_text` (the find routines share one implementation per back end, differing only in the boundary test). Written in Bone: `is_boundary`, `find`, `contains`, `starts_with`, `ends_with`, `split`, `join`, `trim`, `replace`, `code_point_at`, `next_boundary`, `code_points`, `code_point_text`, `to_text_base`, `to_int_base`, `get` on bytes. All are `effects { pure }` and may be used in contracts.

## 3. Decisions for the owner

1. **Are bytes and code points `Int64`, with no `Byte` or `Char` type?** Recommend yes: `Int64` is "the only integer type", byte arithmetic (LEB128, UTF-8) needs no conversions, and the range is stated by contracts and checked where bytes are built. Alternatives: a distinct `Byte`/`Char` (needs `.value` and construction everywhere a lexer touches a byte), or a refined `Int64` (adds a predicate check to every element read).
2. **Are text positions byte offsets, with an offset inside a character a precondition violation?** Recommend yes: every operation is constant-time per step, and it matches how `length` already treats invalid UTF-8. Alternatives: scalar indices (each `slice` or `find` becomes O(n) from the start, so a lexer is quadratic); byte offsets with no boundary rule (a slice can split a character and produce invalid UTF-8 from valid text).
3. **Are bytes literals and appends written with list syntax (`let b: Bytes = [0x41]`, `out += [x]`), plus `0x` literals?** Recommend yes: no new syntax beyond hex literals, and `+= [x]` compiles to a direct append with no allocation, which a Wasm emitter in Bone needs (the Wasm heap is never freed during a call). Alternatives: a `bytes_of(List<Int64>)` function and a `push(inout out, byte)` intrinsic (slower: an `inout` collection is copied per call, @data-gaps), or a `Bytes += Int64` operator (inconsistent with lists, where `+` of one element is rejected).
4. **Does decoding invalid UTF-8 return `Option.none` (`to_text(bytes) -> Option<Text>`)?** Recommend yes, mirroring `to_int`. Alternatives: a failing function with an error type `Utf8Error { offset }` (more information, but `try` at every call); lossy decoding with U+FFFD (never fails, silently changes data). Text from the host stays unvalidated either way.
5. **Are prelude preconditions reported at the program's call instead of at the clause?** Recommend yes: the contracts of `slice` and friends then state their domain, and the report points into the program's source with no new runtime code. Alternative: no `requires` on these intrinsics and a dedicated runtime error per operation located at the call, as `xs[i]` does (`BONE-RUNTIME-TEXT-BOUNDARY` and an extended `INDEX-OUT-OF-RANGE`), which keeps the contract rules unchanged but hides the domain from the signature.

## 4. Implementation sketch

| Area | Change | Lines |
| --- | --- | --- |
| `src/lexer.c`, `src/entry_arguments.c`, formatter | `0x` literals, `BONE-LEX-004`; reading `Bytes` arguments | 80 |
| `src/intrinsic.c`, `include/bone/intrinsic.h`, `src/hir.c` | nine intrinsic names; `slice`, `find`, `find_from`, `to_text`, `get`, `length` overloaded on `Bytes` | 40 |
| `src/typecheck.c` | `Bytes` joinable, indexable (not a place), ordered, literal with expected type `Bytes`, `+= [..]`, `BONE-TYPE-041` | 250 |
| `src/ir.c`, `src/ir_writes.c`, `src/ownership.c` | bytes literal and index nodes (or list nodes tagged by type), direct-append node; prelude `requires` evaluated at the caller | 250 |
| `src/interpreter*.c`, `include/bone/interpreter.h` | `BONE_INTERPRETER_VALUE_BYTES` sharing `BoneInterpreterText`; nine intrinsics; UTF-8 validation; rendering `[0x..]`; budgets | 500 |
| `src/wasm_emit_*.c`, `docs/wasm-backend.md` | routines `bone:bytes_at`, `bone:bytes_from_list`, `bone:text_slice`, `bone:find`, `bone:matches_at`, `bone:utf8_valid`; `Bytes` growth reusing the text spare-room local; equality/ordering reuse text routines | 700 |
| `src/program_description.c`, `host/bone.mjs`, `src/wasm_host.c` | a `Bytes` type tag; `Uint8Array` in and out | 80 |
| `src/prelude.bone` | declarations and the Bone-written functions | 300 |
| `docs/specification.typ`, README | as in section 2 | 200 |

About 2,400 lines including docs, excluding tests.

**Hard parts.** (a) Prelude preconditions at the caller: the IR must evaluate a prelude function's `requires` in the caller's frame with the call's span, and the callee must not evaluate them again; this is one lowering both back ends inherit. (b) `Bytes` `+=` in Wasm must reuse the text spare-room mechanism (`bone.text.spare`) without weakening its invariant; `to_bytes` is a lending read that resets the spare address, so a text and bytes never share growing room. (c) `+= [e1, e2]` must evaluate the elements left to right and check each byte before writing any, so a defect leaves nothing half-appended observable (the run stops anyway, but `ensures` on `old` values is not affected). (d) Typing a list literal against an expected `Bytes` reuses the literal-inference path of @literals; `[]` with no expected type stays `BONE-TYPE-035`. (e) Identical search results on invalid UTF-8 in both back ends: the boundary test is a single byte mask, written once per back end and covered by the corpus.

**Commits**, each with its tests and the fast suite green in both builds:

1. Hexadecimal literals (lexer, formatter, entry arguments, patterns).
2. Prelude preconditions checked at the caller (no new functions; a test prelude function is not needed: `to_text_base` lands next and exercises it).
3. `byte_length`, `is_boundary`, `slice`, `matches_at`, `find`, `find_from`, `contains`, `starts_with`, `ends_with`, `to_text_base`, `to_int_base`.
4. `split`, `join`, `trim`, `replace`, `code_point_at`, `next_boundary`, `code_points` (Bone only; no back-end change).
5. `Bytes`: type, literals, indexing, `length`, `get`, `+`, `==`, ordering, rendering, arguments, host.
6. `Bytes` `+=` amortized and `+= [..]`, `slice`, `find`, `to_bytes`, `to_text`, `code_point_text`.
7. `examples/lexer`: a Bone lexer in Bone over the corpus, with a slow test comparing its token count with the C lexer's and timing a 1 MB input in both back ends.

## 5. Tests

**Program corpus** (`tests/programs/`, each run in the interpreter and Wasm):

- `hex_literals`: `0x0`, `0xff`, `0xFF_FF`, `0x7fff_ffff_ffff_ffff`, `-0x8000_0000_0000_0000`, hex in a `match` pattern equal to a decimal arm (unreachable-arm diagnostic is a C test).
- `text_byte_offsets`: `byte_length("héllo") == 6`, `is_boundary` at 0, 1, 2, 3, end, past end, negative.
- `text_slice`: ASCII, multi-byte, empty slice, whole text; runs that stop with `REQUIRE-VIOLATION` at the call for `start > end`, end past the text, and an offset inside `é`.
- `text_find`: found, not found, empty needle, `find_from` past a first match, needle at the end, multi-byte needle; `contains`, `starts_with`, `ends_with` with longer needle.
- `text_split_join`: `"a,,b"`, `""`, separator at both ends, multi-byte separator, `join(split(t, s), s) == t`, empty separator stops.
- `text_trim_replace`: leading/trailing mixes, all-whitespace, non-ASCII space kept; replace overlapping candidates (`replace("aaa", "aa", "b") == "ba"`), empty `new`, growth.
- `text_code_points`: ASCII, 2/3/4-byte, combining mark, `code_point_text` round trip, `code_point_text(0xD800)` stops.
- `text_base_conversion`: bases 2, 16, 36, negative, `INT64_MIN`, overflow is none, `"+1"`, `"0x10"`, `""`, `"1_0"` are none, base 1 and 37 stop.
- `text_invalid_utf8_host`: through `Configuration.read` with invalid bytes (extends `capability_host_text_values`): `byte_length`, `is_boundary`, `find`, `code_point_at` gives 65533, `to_text(to_bytes(t)) == none`.
- `bytes_literals_and_index`: literals, `[]` with annotation, `b[i]`, `get`, index -1 and `length` stop with the message for bytes, computed element 256 stops with `BYTE-OUT-OF-RANGE` at the element.
- `bytes_append_value_semantics`: `+=` in a loop of 200,000 bytes (time and memory bounded), `let before = out` then append leaves `before` unchanged, `+=` through a field and an `inout` parameter, `+= [x, y]`.
- `bytes_equality_ordering`: `==`, `<` with prefix, as map keys.
- `bytes_utf8`: `to_bytes` of multi-byte text, `to_text` on overlong `[0xc0, 0x80]`, surrogate `[0xed, 0xa0, 0x80]`, above U+10FFFF, truncated sequence, valid round trip.
- `bytes_entry_argument`: entry parameter `Bytes` given as `[0x00, 0x61]`, printing `length`; a malformed argument exits 2.
- `bytes_leb128`: unsigned and signed LEB128 encoders in Bone checked against known encodings (the shape the Wasm back end needs).

**C unit tests:** `frontend_tests.c` for `BONE-LEX-004` (`0x`, `0xg`, `0x_1`, `0x1_`) and the overflow of a hex literal (`BONE-TYPE-029`); `typecheck_tests.c` for `BONE-TYPE-041` (`[256]`, `["a"]` as `Bytes`, `out += [true]`), `BONE-TYPE-036` (`b["x"]`), `BONE-TYPE-025` (`b[0] = 1`), `BONE-TYPE-037` (`for x in b`), `BONE-TYPE-002` (`b + "x"`, `b == "x"`), `BONE-TYPE-035` (`let b = []`); `interpreter_tests.c` for the step charge of `find` and the text-budget charge of `slice` and bytes `+=`; a host test in the CLI suite for `Uint8Array` arguments through `host/bone.mjs`.

## 6. What it does NOT do

- No host capability that reads or writes bytes or files. A self-hosted compiler needs one (`Console.write_bytes`, a file system); that belongs to the host-profile design and is the first consumer of `Bytes` at the boundary.
- No bitwise operators or shifts on `Int64`. LEB128 and UTF-8 encoders are written with `/` and `%` here; a separate design should add them before the Wasm back end in Bone.
- No validation of text from the host, no lossy decoding, no Unicode normalization, case mapping, graphemes or Unicode whitespace in `trim`.
- No `Char` or `Byte` type, no `for` over a text or bytes, no bytes patterns, no text indexing `text[i]`, no assignment to `bytes[i]`.
- No new text-literal escapes (`\x`, `\u{...}`); `code_point_text` and bytes literals cover them.
- No substring views: `slice` copies, so its cost and memory are proportional to its result.
- No faster map lookup; keyword tables in a lexer should be a `match` on `Text` literal patterns.
````
