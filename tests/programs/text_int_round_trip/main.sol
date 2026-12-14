module programs.text_int_round_trip

enum Parsed {
    number(value: Int64),
    rejected,
}

function parse(text: Text) -> Parsed effects { pure } {
    return match to_int(text) {
        some(value) => Parsed.number(value)
        none => Parsed.rejected
    }
}

// Formatting then parsing gives the value back, for every Int64.
function round_trip(value: Int64) -> Int64 effects { pure }
ensures { result == value }
{
    return match parse(to_text(value)) {
        number(parsed) => parsed
        rejected => 0
    }
}

// Text arithmetic: a leading "-" negates, a trailing "0" multiplies by ten,
// and either is rejected when the result leaves Int64. -1 stands for none.
function negated(value: Int64) -> Int64 effects { pure } {
    return match parse("-" + to_text(value)) {
        number(parsed) => parsed
        rejected => 0 - 1
    }
}

function times_ten(value: Int64) -> Int64 effects { pure } {
    return match parse(to_text(value) + "0") {
        number(parsed) => parsed
        rejected => 0 - 1
    }
}

/// The value main prints.
public function launch(mode: Int64, value: Int64) -> Int64 effects { pure } {
    if mode == 0 { return round_trip(value) }
    if mode == 1 { return negated(value) }
    return times_ten(value)
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, mode: Int64, value: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(mode, value)) + "\n")
    return 0
}
