module programs.failure_rejected_syntax.unreachable_arm

enum Problem {
    bad,
    worse,
}

function risky(value: Int64) -> Int64 effects { fails<Problem> } {
    if value < 0 { fail Problem.bad }
    if value > 100 { fail Problem.worse }
    return value
}

function after_whole_type(value: Int64) -> Int64 effects { pure } {
    return try risky(value) recover {
        Problem => 0
        bad => 1
    }
}

function repeated_variant(value: Int64) -> Int64 effects { pure } {
    return try risky(value) recover {
        bad => 0
        worse => 1
        bad => 2
    }
}

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    return a
}
