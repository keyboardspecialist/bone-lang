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

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return classify(Reading.value(a), b) * 10 + classify(Reading.missing, b)
}
