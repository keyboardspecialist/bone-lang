module programs.failure_rejected_guards.error_type_not_declared

enum Problem {
    bad,
}

// Text is not one of the declared error types.
function checked(value: Int64) -> Int64
effects { fails<Problem> }
fails { "negative" when value < 0 }
{
    return value
}

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    return a
}
