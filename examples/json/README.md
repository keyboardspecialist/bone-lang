# JSON

A JSON reader and formatter: it reads a file from a directory granted with
`--dir`, parses it as RFC 8259 JSON, and prints it formatted on standard
output, as Python's `json.dumps(value, indent=2, ensure_ascii=False)` prints
it, followed by a line feed. When the file is not JSON it prints where and
why on standard error, `name:line:column: message (offset N)`, and exits with
1; when the file cannot be read it exits with 3.

```sh
bone run examples/json --dir=source=tests/programs/example_json/files -- document.json
bone run --wasm examples/json --dir=source=. -- data/input.json
bone test examples/json
```

- `value.bone`: the `Json` enum, `JsonError` and its messages.
- `read.bone`: `parse(input: Bytes) -> Json`, which `fails<JsonError>`.
- `write.bone`: `format(value: Json) -> Text`.
- `main.bone`: the entry point.
- `tests.bone`: the example's tests.

## Choices

- **Numbers.** Bone has no floating-point type. A number written without a
  fraction or an exponent that fits in Int64 is `Json.integer(value)`; every
  other number is `Json.number(spelling)`, the text it was written as, and is
  printed unchanged. So `-0` prints as `0`, and `1.50`, `1E2` and
  `18446744073709551616` print as written (Python prints the first two as
  `1.5` and `100.0`).
- **Objects** keep their members in order, duplicate keys included (Python
  keeps the last value of a duplicate key, at the place of the first).
- **Text.** The input must be UTF-8 as a whole (shortest forms, no encoded
  surrogates, nothing above U+10FFFF); the first invalid byte is reported
  before any other error, as `parse`'s `fails` clause says. Strings may not
  contain unescaped characters below U+0020. Every escape of RFC 8259 is
  decoded; a `\u` escape of a high surrogate must be followed by the escape
  of a low one, and an unpaired surrogate is an error, since a Bone `Text`
  cannot hold one. Output escapes only `"`, `\` and the characters below
  U+0020 (`\b \f \n \r \t`, others as `\u00XX`); everything else is written
  as UTF-8.
- **Positions.** Offsets count bytes from 0; lines and columns count from 1,
  lines end at line feeds, and columns count characters.
- **Depth.** Arrays and objects may nest 512 levels (`deepest()`); a deeper
  document is an error, not a stack overflow, in every back end.

## Measurements

`tests/stress/json/run.py` on documents from `tests/json_example.py`'s
generator (mixed values, irregular whitespace, escapes), Release build,
Intel Core i9-9900K, macOS; median of three runs, and the largest peak
resident memory. The output of every run equals
Python's.

| Input | `bone run` | `bone run --wasm` | `bone run --wasm -O` |
| --- | --- | --- | --- |
| 1.1 MB | 3.43 s, 58 MB | 0.17 s, 42 MB | 0.31 s, 52 MB |
| 10.5 MB | 33.8 s, 219 MB | 1.13 s, 148 MB | 0.93 s, 158 MB |

The times include compiling the program (and, for `-O`, optimizing the
module: about 0.2 s). The interpreter spends about 1 µs on each pass through
a simple loop, so its time is linear in the input and dominated by the parser
looking at each byte.
