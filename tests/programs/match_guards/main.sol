module programs.match_guards

enum Reading {
    value(amount: Int64),
    missing,
}

function classify(reading: Reading, limit: Int64) -> Int64 effects { pure } {
    return match reading {
        value(amount) if amount > limit => 3
        value(amount) if amount == limit => 2
        value(amount) => 1
        missing => 0
    }
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return classify(Reading.value(a), b) * 10 + classify(Reading.missing, b)
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, a: Int64, b: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(a, b)) + "\n")
    return 0
}
