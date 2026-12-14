module programs.failure_rejected_recover_typed.arm_types_differ_with_success_arm

enum Problem {
    bad,
    worse(code: Int64),
}

function risky(value: Int64) -> Int64 effects { fails<Problem> } {
    if value < 0 { fail Problem.bad }
    if value > 100 { fail Problem.worse(value) }
    return value
}

// With a success arm every arm yields one common type: Bool and Int64 differ.
function mixed(value: Int64) -> Bool effects { pure } {
    return try risky(value) recover {
        result_value: Int64 => true
        bad => false
        worse(code) => code
    }
}

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    return a
}
