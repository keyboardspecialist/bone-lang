# Lexer

Counts the tokens of a Bone source with the Bone lexer of the front end in
[`compiler/`](../../compiler), which it names as a dependency in
`bone.package`. The lexer reads the source as `Bytes`, looks at one byte at a
time by offset, and takes keywords out with `slice` and a `match` on `Text`
literals, so it runs in time linear in the size of its input. This example
groups its tokens as `tests/lexer_counts.c` groups the C lexer's: whitespace,
line breaks, comments, identifiers, keywords, integers, characters, texts,
punctuation, and bytes that start no token.

- `count.bone` counts the tokens of each group without keeping them.
- `main.bone` takes a source text and a number of copies, lexes the source
  repeated that many times, and prints one `kind count` line per group.
- `tests.bone` holds the `test` blocks.

## Running it

From the repository root, with a `bone` executable (for `--wasm`, one built
with the WebAssembly back end):

```sh
bone run examples/lexer -- "$(cat compiler/lexer.bone)" 1
bone run --wasm examples/lexer -- "$(cat compiler/lexer.bone)" 100
bone test examples/lexer
```

`tests/lexer_example.py` (CTest `lexer_example`) compares its counts with
the C lexer's on every `.bone` file of the corpus and the examples, and times
a 1 MB input. In a Wasm build it builds the example once and its module does
the lexing, with one file lexed in the interpreter as well; otherwise the
interpreter does it all. In a Debug build the interpreter takes about 10 s
for 1 MB and WebAssembly well under a second.
