# Lexer

Counts the tokens of a Bone source with the Bone lexer of the front end in
[`compiler/`](../../compiler), which it names as a dependency in
`bone.package`. The lexer reads the source as `Bytes`, looks at one byte at a
time by offset, and takes keywords out with `slice` and a `match` on `Text`
literals, so it runs in time linear in the size of its input. This example
counts its tokens in groups: whitespace,
line breaks, comments, identifiers, keywords, integers, characters, texts,
punctuation, and bytes that start no token.

- `count.bone` counts the tokens of each group without keeping them.
- `main.bone` takes a source text and a number of copies, lexes the source
  repeated that many times, and prints one `kind count` line per group.
- `tests.bone` holds the `test` blocks.

## Running it

From the repository root, with a `bone` executable:

```sh
bone run examples/lexer -- "$(cat compiler/lexer.bone)" 100
bone test examples/lexer
```

`tests/lexer_example.py` (CTest `lexer_example`) counts a 1 MB input, checks
that the counts are those of one copy times the number of copies, and prints
the time it takes, well under a second.
