module programs.failure_fails_clause_patterns

record Limit {
    maximum: Int64,
}

function clamp(value: Int64, maximum: Int64) -> Int64
effects { fails<Limit>, fails<(Int64, Bool)>, fails<Text> }
fails {
    "negative maximum" when maximum < 0
    Limit { maximum = maximum } when value > maximum,
    (code, true),
    (code, false)
}
{
    if value < 0 { fail (value, true) }
    if value == 0 { fail (0, value == 1) }
    return value
}

function reject_negative(value: Int64) -> Int64 effects { fails<Int64> }
fails { _ }
{
    if value < 0 { fail value }
    return value
}

/// The value main prints.
public function launch(value: Int64, maximum: Int64) -> Int64 effects { pure } {
    let clamped = try clamp(value, maximum) recover {
        Limit { maximum = m } => m,
        (code, true) => code,
        (code, false) => 0 - 1000
        Text => 0 - 2000
    }
    return clamped * 10 + try reject_negative(value) recover { _ => 1 }
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, value: Int64, maximum: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(value, maximum)) + "\n")
    return 0
}
