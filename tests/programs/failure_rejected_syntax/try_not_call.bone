module programs.failure_rejected_syntax.try_not_call

enum Problem {
    bad,
}

function risky(value: Int64) -> Int64 effects { fails<Problem> } {
    if value < 0 { fail Problem.bad }
    return value
}

function on_name(value: Int64) -> Int64 effects { fails<Problem> } {
    return try value
}

function on_variant(value: Int64) -> Problem effects { fails<Problem> } {
    return try Problem.bad
}

function on_block(value: Int64) -> Int64 effects { fails<Problem> } {
    return try { risky(value) }
}

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    return a
}
