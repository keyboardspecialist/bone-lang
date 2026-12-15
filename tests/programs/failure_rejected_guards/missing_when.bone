module programs.failure_rejected_guards.missing_when

enum Problem {
    bad(code: Int64),
}

// An error expression is not a pattern: without when the line does not parse.
function checked(value: Int64) -> Int64
effects { fails<Problem> }
fails { Problem.bad(value - 1) }
{
    return value
}

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    return a
}
