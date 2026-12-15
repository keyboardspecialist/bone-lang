# The front end in Bone

The start of Bone's compiler written in Bone (ROADMAP, "Self-hosting and real
tools", step 3): a lexer and a recursive-descent parser for the whole
grammar, which build a syntax tree of Bone enums and records with byte spans.
They follow the C front end (`src/lexer.c`, `src/parser.c`) closely, so that
the two accept the same files and report the same first error.

- `lexer.bone` (`lexer`): the token kinds of `include/bone/token.h`,
  `token_at` and `lex`, and the lexer's first error.
- `syntax.bone` (`syntax`): the tree.
- `parser.bone` and `parse_*.bone` (`parser`): `parse`, which returns the
  tree of a file or fails with its first error, as the C compiler reports it:
  an error of the lexer first, then of the parser.
- `format.bone` (`format`): `format_source`, the file as `bone fmt` prints
  it. Like `src/formatter.c`, it lays out the source's tokens and comments
  and takes from the tree what the tokens alone do not say: which lists may
  end with a comma, which `-` and `!` are unary, which `<` and `>` compare,
  where a list or an iteration pattern begins, and the names of import
  groups, which it sorts.
- `main.bone` (`main`): the entry. It reads each file named on the command
  line below the directory `source` and prints `@@ path ok N` and the N
  bytes of the formatted file, or `@@ path error line:col: error[CODE]:
  message`.
- `tests.bone`: the package's tests.

`examples/lexer` uses the lexer as a dependency.

## Running it

```sh
bone run compiler --dir=source=. -- examples/json/main.bone
bone run --wasm compiler --dir=source=. -- compiler/parser.bone compiler/syntax.bone
bone test compiler
```

`tests/compiler_front_end.py` (CTest `compiler_front_end`, label `slow`)
runs it over every `.bone` file of the corpus, the examples, the prelude and
this package, and over two altered copies of each, and compares the result
with `bone fmt` and the C compiler's first diagnostic. On 849 files (0.9 MB)
and their 1698 altered copies, every result agrees. With a Release build on
macOS x86-64 the 849 files take 1.6 s in WebAssembly (four runs, as a run
takes at most 256 arguments) and 15 s in the interpreter; with a Debug build,
1.4 s and 62 s.

## Notes on writing it in Bone

- Keywords cannot name a variant, a field, a parameter or a local, so the
  token kinds end in `_` (`Kind.if_`), and the tree says `recovery`,
  `declared`, `invariants`, `effect_row` where `recover`, `function`,
  `invariant`, `effects` would read best.
- Every recursive function needs a measure. The functions of the expression
  parser call one another through a cycle that each token can enter again,
  so each takes a depth `d`, passes `d + 1` to every call in the cycle, and
  declares `decreases { deepest() - d }`. A `diverge` effect would be the
  alternative, and would spread to every caller. The tree walk in
  `format.bone` recurses on parts of its argument and needs no measure.
- `try` is written at every call that can fail, which in a parser that stops
  at its first error is most calls.
- There is no `if let`: `let some(x) = e else { … }` serves where the other
  case leaves the function, a `match` elsewhere.
- Bytes are compared with character literals, `source[at] == '"'`, and
  classes of them with closed ranges, `'a' ..= 'z'`; the UTF-8 table is
  written in hexadecimal, as the Unicode standard writes it.
- There are no bit operations; the formatter keeps one `List<Bool>` per fact
  where the C formatter keeps one byte of flags per token.
- The value of an `if` used as a statement must be `()`, so a call made for
  its effect on an `inout` parser whose result is not needed is written
  `let _ = advance(inout p)` when it ends such a block.
