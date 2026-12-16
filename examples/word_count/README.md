# Word count

A small tool over a directory: it prints the lines, words and bytes of every
regular file below a root, as `wc` counts them, and their total. It walks
subdirectories through `subdirectory`, reads files as `Bytes`, and names on
standard error what it skipped (a file or directory it may not read, a
symbolic link), exiting with 3 if there was any.

- `count.bone` counts bytes and walks a `ReadDirectory`.
- `main.bone` is the entry point.
- `tests.bone` tests the walk on `FixedTree`, a `ReadDirectory` written in
  Bone, since `bone test` grants no directories.

```sh
bone run examples/word_count --dir=source=docs
bone run --wasm examples/word_count --dir=source=docs
bone test examples/word_count
```

The corpus case `tests/programs/example_word_count` runs it on a fixture tree
in every back end and the JavaScript host.
