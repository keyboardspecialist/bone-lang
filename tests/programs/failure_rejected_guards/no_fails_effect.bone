module programs.failure_rejected_guards.no_fails_effect

enum Problem {
    bad,
}

// The effects declare no fails<…>, so the guard's error type is not declared.
function checked(value: Int64) -> Int64
effects { pure }
fails { Problem.bad when value < 0 }
{
    return value
}

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    return a
}
