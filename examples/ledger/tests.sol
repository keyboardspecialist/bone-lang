module ledger.tests

use ledger.book.Entry
use ledger.book.LedgerError
use ledger.book.alphabetical
use ledger.book.format_cents
use ledger.book.parse_entries
use ledger.book.parse_limit
use ledger.book.report
use ledger.book.totals

test "pairs become entries" {
    let entries = try parse_entries(["alice", "1250", "bob", "-300"])
    entries == [Entry { name = "alice", amount = 1250 }, Entry { name = "bob", amount = -300 }]
}

test "no arguments is an empty ledger" {
    let entries = try parse_entries([])
    length(entries) == 0
}

test "an odd number of arguments is unpaired" {
    let count = try parse_entries(["alice", "1250", "bob"]) recover {
        entries: List<Entry> => 0
        unpaired(count) => count
        LedgerError => -1
    }
    count == 3
}

test "an amount must be a whole number of cents" {
    let found = try parse_entries(["alice", "12.50"]) recover {
        entries: List<Entry> => false
        bad_amount(position, text) => position == 2 && text == "12.50"
        LedgerError => false
    }
    found
}

test "a number in the name position is reported" {
    let found = try parse_entries(["1250", "alice"]) recover {
        entries: List<Entry> => false
        number_as_name(position, _) => position == 1
        LedgerError => false
    }
    found
}

test "a missing limit is none and a bad one fails" {
    let missing = try parse_limit(Option.none)
    let bad = try parse_limit(Option.some("lots")) recover {
        limit: Option<Int64> => false
        bad_limit(text) => text == "lots"
        LedgerError => false
    }
    missing == Option.none && bad
}

test "totals keep first-seen order" {
    let by_name = totals([
            Entry { name = "carol", amount = 5 },
            Entry { name = "alice", amount = 10 },
            Entry { name = "carol", amount = -2 },
        ])
    keys(by_name) == ["carol", "alice"] && by_name["carol"] == 3 && by_name["alice"] == 10
}

test "cents are formatted as dollars" {
    format_cents(1250) == "12.50"
    && format_cents(-5) == "-0.05"
    && format_cents(0) == "0.00"
    && format_cents(-9223372036854775808) == "-92233720368547758.08"
}

test "alphabetical order" alphabetical(["pear", "apple", "fig", "apple"]) == ["apple", "apple", "fig", "pear"]

test "report lines" {
    let entries = [
        Entry { name = "bob", amount = 300 },
        Entry { name = "alice", amount = 1250 },
        Entry { name = "bob", amount = -1000 },
    ]
    report(entries, Option.some(1000)) == [
        "bob    -7.00",
        "alice  12.50  over limit",
        "total 5.50 from 3 entries, 1 over the limit of 10.00",
        "alphabetical: alice bob",
    ]
}
