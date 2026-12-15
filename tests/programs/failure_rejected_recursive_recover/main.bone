module programs.failure_rejected_recursive_recover

enum Problem {
    negative,
}

function even(value: Int64) -> Bool {
    if value < 0 { fail Problem.negative }
    if value == 0 { return true }
    return try odd(value - 1)
}

function odd(value: Int64) -> Bool {
    if value == 0 { return false }
    return try even(value - 1) recover {
        negative => { fail Problem.negative }
    }
}

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    return a
}
