module programs.failure_rejected_removed.question_operator

enum Problem {
    bad,
}

function risky(value: Int64) -> Int64 effects { fails<Problem> } {
    if value < 0 { fail Problem.bad }
    return value
}

function propagate(value: Int64) -> Int64 effects { fails<Problem> } {
    return risky(value)?
}

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    return a
}
