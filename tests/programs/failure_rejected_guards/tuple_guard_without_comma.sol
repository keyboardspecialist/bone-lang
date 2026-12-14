module programs.failure_rejected_guards.tuple_guard_without_comma

// A line that begins with ( continues the condition before it: `low == high (high, low)`.
function ordered(low: Int64, high: Int64) -> Int64
effects { fails<(Int64, Int64)>, fails<Text> }
fails {
    "equal" when low == high
    (high, low) when low > high
}
{
    return high - low
}

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    return a
}
