module programs.failure_fails_clause_patterns

record Limit {
    maximum: Int64,
}

function clamp(value: Int64, maximum: Int64) -> Int64
effects { fails<Limit>, fails<(Int64, Bool)>, fails<Text> }
fails {
    Limit { maximum = m } when value > maximum,
    (code, true) when value < 0,
    (code, false) when value == 0
    Text when maximum < 0
}
{
    if maximum < 0 { fail "negative maximum" }
    if value > maximum { fail Limit { maximum = maximum } }
    if value < 0 { fail (value, true) }
    if value == 0 { fail (0, value == 1) }
    return value
}

function reject_negative(value: Int64) -> Int64 effects { fails<Int64> }
fails { _ when value < 0 }
{
    if value < -5 { fail value }
    return value
}

@entry
public function launch(value: Int64, maximum: Int64) -> Int64 effects { pure } {
    let clamped = try clamp(value, maximum) recover {
        Limit { maximum = m } => m,
        (code, true) => code,
        (code, false) => 0 - 1000
        Text => 0 - 2000
    }
    return clamped * 10 + try reject_negative(value) recover { _ => 1 }
}
