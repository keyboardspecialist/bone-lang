module programs.failure_rejected_guards.old_pattern_form

enum Problem {
    bad,
    short(by: Int64),
}

// The first version wrote a pattern before when; now it must be a value.
function checked(value: Int64) -> Int64
effects { fails<Problem> }
fails {
    bad when value < 0
    short(by) when value > 100
}
{
    return value
}

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    return a
}
