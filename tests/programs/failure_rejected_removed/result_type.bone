module programs.failure_rejected_removed.result_type

enum Problem {
    bad,
}

function legacy(value: Int64) -> Result<Int64, Problem> effects { pure } {
    return value
}

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    return a
}
