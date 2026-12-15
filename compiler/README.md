# The front end in Bone

The start of Bone's compiler written in Bone (ROADMAP, "Self-hosting and real
tools", step 3): a lexer and a recursive-descent parser for the whole
grammar, which build a syntax tree of Bone enums and records with byte spans.
They follow the C front end (`src/lexer.c`, `src/parser.c`) closely, so that
the two accept the same files and report the same errors.

- `lexer.bone` (`lexer`): the token kinds of `include/bone/token.h`,
  `token_at` and `lex`, which returns the tokens and every error of the
  lexer.
- `syntax.bone` (`syntax`): the tree.
- `parser.bone` and `parse_*.bone` (`parser`): `parse`, which returns the
  tree of a file or fails with all its errors, as the C compiler reports
  them: those of the lexer first, then those of the parser. The parser
  records an error in its state and goes on; where the C parser gives up on
  a type, a pattern or a declaration header, it marks the parse abandoned,
  which makes the next token read as the end of the file, so that the
  functions in between return placeholders (`Expr.error`, `Pattern.error`,
  `Type.error`) without reporting more, until the function that recovers
  (at the next declaration, member, method or match arm) clears the mark
  and skips tokens as the C parser does.
- `format.bone` (`format`): `format_source`, the file as `bone fmt` prints
  it. Like `src/formatter.c`, it lays out the source's tokens and comments
  and takes from the tree what the tokens alone do not say: which lists may
  end with a comma, which `-` and `!` are unary, which `<` and `>` compare,
  where a list or an iteration pattern begins, and the names of import
  groups, which it sorts.
- `main.bone` (`main`): the entry. It reads each file named on the command
  line below the directory `source` and prints `@@ path ok N` and the N
  bytes of the formatted file, or `@@ path error N` and N lines
  `line:col: error[CODE]: message`.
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
with `bone fmt` and every diagnostic of the C compiler's lexer and parser,
in order. On 891 files and their 1782 altered copies, every result agrees.
With a Debug build on macOS x86-64 the 891 files take 1.5 s in WebAssembly
(four runs, as a run takes at most 256 arguments). The two disagree on a
file that is not UTF-8, of which the corpus has none: `parse` rejects it with
one error, while the C lexer reports each invalid byte outside a literal
and the parser goes on.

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
- The parser does not fail, so it needs no `try`; an abandoned parse reads
  as the end of the file, and loops test `p.abandoned` so that their measure
  decreases.
- A binding test, `if e is some(x) { … }`, or `let some(x) = e else { … }`
  where the other case leaves the function, takes an option apart.
- Bytes are compared with character literals, `source[at] == '"'`, and
  classes of them with closed ranges, `'a' ..= 'z'`; the UTF-8 table is
  written in hexadecimal, as the Unicode standard writes it.
- The formatter keeps one `List<Bool>` per fact where the C formatter keeps
  one byte of flags per token.
- The value of an `if` used as a statement must be `()`, so a call made for
  its effect on an `inout` parser whose result is not needed is written
  `let _ = advance(inout p)` when it ends such a block.
