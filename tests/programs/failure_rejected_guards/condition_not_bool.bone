module programs.failure_rejected_guards.condition_not_bool

enum Problem {
    bad,
}

function checked(value: Int64) -> Int64
effects { fails<Problem> }
fails { Problem.bad when value - 1 }
{
    return value
}

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    return a
}
