module programs.failure_rejected_syntax.recover_without_arms

enum Problem {
    bad,
}

function risky(value: Int64) -> Int64 effects { fails<Problem> } {
    if value < 0 { fail Problem.bad }
    return value
}

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    return try risky(a) recover { }
}
