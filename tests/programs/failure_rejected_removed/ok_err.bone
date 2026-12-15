module programs.failure_rejected_removed.ok_err

enum Problem {
    bad,
}

function good(value: Int64) -> Int64 effects { pure } {
    return ok(value)
}

function bad(value: Int64) -> Int64 effects { fails<Problem> } {
    return err(Problem.bad)
}

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    return a
}
