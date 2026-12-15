module programs.failure_rejected_recover_typed.type_not_of_the_call

enum Problem {
    bad,
    worse(code: Int64),
}

function risky(value: Int64) -> Int64 effects { fails<Problem> } {
    if value < 0 { fail Problem.bad }
    if value > 100 { fail Problem.worse(value) }
    return value
}

// Text is neither the result type nor an error type of the call.
function other_type(value: Int64) -> Int64 effects { pure } {
    return try risky(value) recover {
        message: Text => 0
        Problem => 1
    }
}

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    return a
}
