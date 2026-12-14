module programs.failure_recover_patterns

record Position {
    line: Int64,
    column: Int64,
}

enum Reason {
    too_long(limit: Int64),
    empty,
}

enum ParseError {
    blank,
    bad_digit(position: Position),
    nested(reason: Reason),
    out_of_range(low: Int64, high: Int64),
}

record Rejected {
    code: Int64,
    retry: Bool,
}

enum Severity {
    minor,
    major(weight: Int64),
}

enum Summary {
    unusable(width: Int64),
}

function parse(kind: Int64) -> Int64 effects { fails<ParseError> } {
    if kind == 1 { fail ParseError.blank }
    if kind == 2 { fail ParseError.bad_digit(Position { line = 3, column = 7 }) }
    if kind == 3 { fail ParseError.nested(Reason.too_long(80)) }
    if kind == 4 { fail ParseError.nested(Reason.empty) }
    if kind == 5 { fail ParseError.out_of_range(1, 9) }
    if kind == 6 { fail ParseError.nested(Reason.too_long(120)) }
    return 100
}

function parse_code(kind: Int64) -> Int64 effects { panic, fails<Summary> } {
    let value = try parse(kind) recover {
        blank => 0
        bad_digit(Position { line = line, column = column }) => line * 100 + column
        nested(too_long(limit)) if limit > 100 => {
            panic "line limit exceeded"
        }
        nested(too_long(limit)) => {
            let excess = limit - 72
            excess * 10
        }
        nested(empty()) => { return 0 - 1 }
        out_of_range(low, high) => { fail Summary.unusable(high - low) }
    }
    return value + 1
}

function submit(kind: Int64) -> Int64
effects { fails<Rejected>, fails<(Int64, Int64)>, fails<Bool> } {
    if kind == 1 { fail Rejected { code = 42, retry = true } }
    if kind == 2 { fail Rejected { code = 43, retry = false } }
    if kind == 3 { fail (6, 5) }
    if kind == 4 { fail true }
    if kind == 5 { fail false }
    return 200
}

function submit_code(kind: Int64) -> Int64 effects { pure } {
    return try submit(kind) recover {
        (left, right) => left * 10 + right
        Rejected { code = code, retry = true } => code
        Rejected { retry = false } => 0 - 1
        true => 1000
        false => 2000
    }
}

function classify(kind: Int64) -> Bool
effects { fails<Severity>, fails<Int64>, fails<Text> } {
    if kind == 1 { fail Severity.minor }
    if kind == 2 { fail Severity.major(5) }
    if kind == 3 { fail 77 }
    if kind == 4 { fail "unreadable" }
    return true
}

function classify_code(kind: Int64) -> Int64 effects { pure } {
    let classified = try classify(kind) recover {
        Severity => { return 1 }
        Int64 => { return 2 }
        Text => { return 3 }
    }
    if classified { return 300 }
    return 0
}

function attempt(kind: Int64) -> Int64 effects { fails<Int64> } {
    if kind == 1 { fail 9 }
    return 400
}

function attempt_code(kind: Int64) -> Int64 effects { pure } {
    return try attempt(kind) recover { _ => 0 - 7 }
}

/// The value main prints.
public function launch(group: Int64, kind: Int64) -> Int64
effects { panic, fails<Summary> } {
    if group == 1 { return try parse_code(kind) }
    if group == 2 { return submit_code(kind) }
    if group == 3 { return classify_code(kind) }
    return attempt_code(kind)
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, group: Int64, kind: Int64) -> Int64
effects { console.write<console>, panic, fails<Summary> } {
    console.write(to_text(try launch(group, kind)) + "\n")
    return 0
}
