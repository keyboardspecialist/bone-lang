module programs.failure_recover_success_arm

enum ParseError {
    empty,
    bad_digit(position: Int64),
}

enum Outcome {
    parsed(value: Int64),
    failed(error: ParseError),
}

function parse(code: Int64) -> Int64
effects { fails<ParseError> }
fails {
    ParseError.empty when code < 0
    ParseError.bad_digit(code) when code > 9
}
{
    return code
}

function check(code: Int64) -> ()
effects { fails<ParseError> }
fails { ParseError.empty when code < 0 }
{
}

function split(code: Int64) -> (Int64, Int64)
effects { fails<ParseError> }
fails { ParseError.empty when code < 0 }
{
    return (code / 10, code - code / 10 * 10)
}

function bool_code(value: Bool) -> Int64 effects { pure } {
    if value { return 1 }
    return 0
}

// To Bool, success arm first.
function parses(code: Int64) -> Bool effects { pure } {
    return try parse(code) recover {
        value: Int64 => true
        ParseError => false
    }
}

// To an enum of the program's own, success arm in the middle.
function outcome(code: Int64) -> Outcome effects { pure } {
    return try parse(code) recover {
        empty => Outcome.failed(ParseError.empty)
        value: Int64 => Outcome.parsed(value)
        error: ParseError => Outcome.failed(error)
    }
}

function outcome_code(code: Int64) -> Int64 effects { pure } {
    return match outcome(code) {
        parsed(value) => value
        failed(error) => {
            match error {
                empty => 0 - 1
                bad_digit(position) => 0 - 100 - position
            }
        }
    }
}

// To (), success arm last: every arm counts into an inout counter.
function tally(code: Int64, parsed: inout Int64, failed: inout Int64) -> () effects { pure } {
    try parse(code) recover {
        empty => { failed += 1 }
        bad_digit(position) => { failed += position }
        value: Int64 => { parsed += value }
    }
}

function tally_code(code: Int64) -> Int64 effects { pure } {
    var parsed = 0
    var failed = 0
    tally(code, parsed, failed)
    tally(code + 1, parsed, failed)
    return parsed * 1000 + failed
}

// The type test ignores the result.
function digit_kind(code: Int64) -> Int64 effects { pure } {
    return try parse(code) recover {
        bad_digit(position) => 0 - position
        Int64 => 1
        empty => 0
    }
}

// A unit-returning call: () and nothing: () are success arms.
function checked(code: Int64) -> Int64 effects { pure } {
    if code > 100 {
        return try check(code - 200) recover {
            ParseError => 0 - 2
            nothing: () => 2
        }
    }
    return try check(code) recover {
        ParseError => 0 - 1
        () => 1
    }
}

function split_sum(code: Int64) -> Int64 effects { pure } {
    return try split(code) recover {
        pair: (Int64, Int64) => pair.0 + pair.1
        ParseError => 0 - 1
    }
}

// Error arms leave the function; the success arm gives the value.
function first_digit_or_leave(code: Int64) -> Int64 effects { pure } {
    let doubled = try parse(code) recover {
        empty => { return 0 - 1 }
        value: Int64 => value * 2
        bad_digit(position) => { return 0 - position }
    }
    return doubled + 1000
}

// The whole expression is the condition of an if.
function small(code: Int64) -> Int64 effects { pure } {
    if try parse(code) recover {
        value: Int64 => value < 5
        ParseError => false
    } {
        return 1
    }
    return 0
}

function lookup(code: Int64) -> Option<Int64>
effects { fails<Option<Text>> }
fails { Option.some("negative") when code < 0 }
{
    if code == 0 { return Option.none }
    return Option.some(code)
}

// The result type and the error type are both Option: the arms name them in full.
function looked_up(code: Int64) -> Int64 effects { pure } {
    return try lookup(code) recover {
        missing: Option<Text> => {
            if missing == Option.some("negative") { 0 - 1 } else { 0 - 2 }
        }
        found: Option<Int64> => {
            match found {
                some(value) => value
                none => 0
            }
        }
    }
}

// rule 1: Bool; 2: Outcome; 3: (); 4: type test; 5: unit call; 6: tuple; 7: return; 8: condition;
// 9: result and error are two instances of Option
/// The value main prints.
public function launch(rule: Int64, code: Int64) -> Int64 effects { pure } {
    if rule == 1 { return bool_code(parses(code)) }
    if rule == 2 { return outcome_code(code) }
    if rule == 3 { return tally_code(code) }
    if rule == 4 { return digit_kind(code) }
    if rule == 5 { return checked(code) }
    if rule == 6 { return split_sum(code) }
    if rule == 7 { return first_digit_or_leave(code) }
    if rule == 8 { return small(code) }
    return looked_up(code)
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, rule: Int64, code: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(rule, code)) + "\n")
    return 0
}
