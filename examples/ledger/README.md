# Ledger

This example totals a small ledger given on the command line. The arguments
alternate between a name and an amount in cents; the optional `limit`
setting marks every name whose total is above it. The report lists each
name's total in the order the names first appear, then the overall total and
the names in alphabetical order.

It shows text operations (`+`, `length`, `to_text`, `to_int`, ordering with
`<`), a `List` and a `Map`, `for` loops, a lambda passed to `sort_by`,
quantifiers in contracts, and a `fails<LedgerError>` path for bad input that
the entry point recovers from.

- `book.bone` holds the ledger logic: parsing, totals, formatting, the report.
  Every function is pure except the two parsers, which can fail.
- `main.bone` takes the arguments as a `List<Text>` parameter, reads the
  configuration, recovers from `LedgerError` by printing what is wrong and
  returning exit status 2, and prints the report.
- `tests.bone` holds the `test` blocks.

## Running it

From the repository root, with a `bone` executable (for `--wasm`, one built
with the WebAssembly back end):

```sh
bone run examples/ledger -- alice 1250 bob -300 alice 400 carol 99
bone run --wasm examples/ledger -- alice 1250 bob -300 alice 400 carol 99
bone run --wasm -O examples/ledger -- alice 1250 bob -300 alice 400 carol 99
```

All three print the same report and exit with status 0:

```text
alice  16.50
bob    -3.00
carol   0.99
total 14.49 from 4 entries
alphabetical: alice bob carol
```

With a limit of 1000 cents (`bone run --config=limit=1000 examples/ledger -- …`
with the same arguments) alice is over it:

```text
alice  16.50  over limit
bob    -3.00
carol   0.99
total 14.49 from 4 entries, 1 over the limit of 10.00
alphabetical: alice bob carol
```

Input that is not a ledger is reported, not a crash; each of these exits
with status 2:

| Command | Prints |
|---|---|
| `bone run examples/ledger -- alice 1250 bob` | `error: expected name and amount pairs, but got 3 arguments` |
| `bone run examples/ledger -- alice 12.50` | `error: argument 2 should be an amount in cents, not "12.50"` |
| `bone run examples/ledger -- 1250 alice` | `error: argument 1 should be a name, not the number 1250` |
| `bone run --config=limit=lots examples/ledger -- alice 5` | `error: the limit setting should be an amount in cents, not "lots"` |

Totals so large that they do not fit in an `Int64` are not a recoverable
error: adding them stops the program with `BONE-RUNTIME-INTEGER-OVERFLOW`, as
any checked arithmetic does. Names are aligned by counting characters
(Unicode scalar values), so wide characters such as `日本` line up only
approximately.

## Testing it

```sh
bone test examples/ledger
bone test --wasm examples/ledger
```

Both run the ten tests in `tests.bone` and print `10 tests, 10 passed, 0
failed`. The tests use `recover` with a success arm to check which error a
bad input produces, for example:

```bone
let found = try parse_entries(["alice", "12.50"]) recover {
    entries: List<Entry> => false
    bad_amount(position, text) => position == 2 && text == "12.50"
    LedgerError => false
}
```

## The contract view

`bone contracts examples/ledger` prints the public declarations without their
bodies: the `LedgerError` and `Entry` types, each function's signature,
effects and contracts, and the entry point with the capabilities it uses.
Two of them:

```bone
public function parse_entries(arguments: List<Text>) -> List<Entry>
effects { fails<LedgerError> }
ensures {
    length(result) * 2 == length(arguments)
    all index in 0 .. length(result) { result[index].name == arguments[2 * index] }
    all entry in result { length(entry.name) > 0 }
}
fails {
    LedgerError.unpaired(length(arguments)) when length(arguments) % 2 != 0
    missing_name(_)
    number_as_name(_, _)
    bad_amount(_, _)
}

public function totals(entries: List<Entry>) -> Map<Text, Int64>
effects { pure }
ensures {
    length(result) <= length(entries)
    all entry in entries { get(result, entry.name) != Option.none }
    sum (_, total) in result { total } == sum entry in entries { entry.amount }
}
```

From this view alone a reader learns that an odd number of arguments is
rejected before parsing starts, which other errors parsing can produce, that
each entry's name is taken from every other argument, and that `totals`
neither loses nor invents money: every name gets a total and the totals add
up to the sum of the entries. The entry point's signature shows that the
program's only inputs are its arguments, as an `arguments: List<Text>`
parameter, and its configuration, and its `effects` show that it only writes
to the console and reads that configuration. These contracts are checked at run time in every back end, so
a change to `totals` that dropped an amount would stop the program with
`BONE-RUNTIME-ENSURE-VIOLATION` instead of printing a wrong report.
