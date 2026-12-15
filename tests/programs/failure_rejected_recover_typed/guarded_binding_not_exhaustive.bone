module programs.failure_rejected_recover_typed.guarded_binding_not_exhaustive

enum Problem {
    bad,
    worse(code: Int64),
}

function risky(value: Int64) -> Int64 effects { fails<Problem> } {
    if value < 0 { fail Problem.bad }
    if value > 100 { fail Problem.worse(value) }
    return value
}

// A guarded binding does not complete Problem: worse is still missing.
function guarded_binding(value: Int64) -> Int64 effects { pure } {
    return try risky(value) recover {
        error: Problem if error == Problem.bad => 0
        bad => 1
    }
}

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    return a
}
