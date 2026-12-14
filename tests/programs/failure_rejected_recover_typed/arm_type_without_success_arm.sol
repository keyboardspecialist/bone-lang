module programs.failure_rejected_recover_typed.arm_type_without_success_arm

enum Problem {
    bad,
    worse(code: Int64),
}

function risky(value: Int64) -> Int64 effects { fails<Problem> } {
    if value < 0 { fail Problem.bad }
    if value > 100 { fail Problem.worse(value) }
    return value
}

// Without a success arm each arm yields the call's result type, Int64.
function not_result_type(value: Int64) -> Int64 effects { pure } {
    return try risky(value) recover {
        bad => false
        worse(code) => code
    }
}

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    return a
}
