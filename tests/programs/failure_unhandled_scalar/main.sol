module programs.failure_unhandled_scalar

type Cents = distinct Int64
type Percent = refined Int64 where self >= 0 && self <= 100

record Rejected {
    code: Int64,
    reason: Text,
}

record Empty {}

enum AccountError {
    frozen,
    overdrawn(short: Int64),
}

record Line {
    position: (Int64, Int64),
    price: Cents,
}

enum Batch {
    accepted(count: Int64),
    partial(line: Line, error: AccountError, note: Option<Text>),
}

function check(kind: Int64) -> Int64
effects {
    fails<Int64>, fails<Bool>, fails<()>, fails<Text>, fails<(Int64, Text, Bool)>,
    fails<Rejected>, fails<Empty>, fails<AccountError>, fails<Batch>, fails<Cents>,
    fails<Percent>, fails<Option<Int64>>
} {
    if kind == 1 { fail 42 }
    if kind == 2 { fail 0 - 7 }
    if kind == 3 { fail -9223372036854775807 - 1 }
    if kind == 4 { fail true }
    if kind == 5 { fail false }
    if kind == 6 { fail () }
    if kind == 7 { fail "plain" }
    if kind == 8 { fail "say \"hi\"\\path\nnext\rback\tend" }
    if kind == 9 { fail "" }
    if kind == 10 { fail (1, "a", false) }
    if kind == 11 { fail Rejected { code = 3, reason = "late" } }
    if kind == 12 { fail Empty {} }
    if kind == 13 { fail AccountError.frozen }
    if kind == 14 { fail AccountError.overdrawn(0 - 10) }
    if kind == 15 {
        fail Batch.partial(
            Line { position = (2, 0 - 4), price = Cents(250) },
            AccountError.overdrawn(5),
            Option.some("tab\there"),
        )
    }
    if kind == 16 { fail Batch.accepted(12) }
    if kind == 17 { fail Cents(0 - 250) }
    if kind == 18 { fail Percent(75) }
    if kind == 19 { fail Option.some(3) }
    if kind == 20 {
        let none: Option<Int64> = Option.none
        fail none
    }
    if kind == 21 { fail "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaabbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb" }
    if kind == 22 { fail Rejected { code = 1, reason = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaabbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb" } }
    if kind == 23 { fail "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx\nafter" }
    return kind
}

/// The value main prints.
public function launch(kind: Int64) -> Int64
effects {
    fails<Int64>, fails<Bool>, fails<()>, fails<Text>, fails<(Int64, Text, Bool)>,
    fails<Rejected>, fails<Empty>, fails<AccountError>, fails<Batch>, fails<Cents>,
    fails<Percent>, fails<Option<Int64>>
} {
    return try check(kind)
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, kind: Int64) -> Int64
effects { console.write<console>, fails<Int64>, fails<Bool>, fails<()>, fails<Text>, fails<(Int64, Text, Bool)>, fails<Rejected>, fails<Empty>, fails<AccountError>, fails<Batch>, fails<Cents>, fails<Percent>, fails<Option<Int64>> } {
    console.write(to_text(try launch(kind)) + "\n")
    return 0
}
