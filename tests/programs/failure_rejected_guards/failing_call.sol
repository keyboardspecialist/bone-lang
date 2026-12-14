module programs.failure_rejected_guards.failing_call

enum Problem {
    bad(code: Int64),
}

function risky(value: Int64) -> Int64 effects { fails<Problem> } {
    if value < 0 { fail Problem.bad(value) }
    return value
}

function in_condition(value: Int64) -> Int64
effects { fails<Problem> }
fails { Problem.bad(value) when try risky(value) > 10 }
{
    return value
}

function in_error_expression(value: Int64) -> Int64
effects { fails<Problem> }
fails { Problem.bad(try risky(value)) when value > 10 }
{
    return value
}

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    return a
}
