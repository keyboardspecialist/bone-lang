module programs.failure_rejected_recover_typed.arm_after_typed_binding

enum Problem {
    bad,
    worse(code: Int64),
}

function risky(value: Int64) -> Int64 effects { fails<Problem> } {
    if value < 0 { fail Problem.bad }
    if value > 100 { fail Problem.worse(value) }
    return value
}

function after_binding(value: Int64) -> Int64 effects { pure } {
    return try risky(value) recover {
        error: Problem => 0
        bad => 1
    }
}

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    return a
}
