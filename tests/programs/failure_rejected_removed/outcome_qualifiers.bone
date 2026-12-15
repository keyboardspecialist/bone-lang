module programs.failure_rejected_removed.outcome_qualifiers

enum Problem {
    bad,
}

function checked(value: Int64) -> Int64 effects { fails<Problem> }
ensures {
    success => result == value
    failure => value < 0
}
{
    if value < 0 { fail Problem.bad }
    return value
}

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    return a
}
