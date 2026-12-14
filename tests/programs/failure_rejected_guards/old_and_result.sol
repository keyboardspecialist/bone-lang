module programs.failure_rejected_guards.old_and_result

enum Problem {
    bad(code: Int64),
}

function old_in_error_expression(value: inout Int64) -> Int64
effects { fails<Problem> }
fails { Problem.bad(old(value)) when value < 0 }
{
    return value
}

function result_in_error_expression(value: Int64) -> Int64
effects { fails<Problem> }
fails { Problem.bad(result) when value < 0 }
{
    return value
}

function old_in_condition(value: inout Int64) -> Int64
effects { fails<Problem> }
fails { Problem.bad(value) when old(value) < 0 }
{
    return value
}

function result_in_condition(value: Int64) -> Int64
effects { fails<Problem> }
fails { Problem.bad(value) when result < 0 }
{
    return value
}

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    return a
}
