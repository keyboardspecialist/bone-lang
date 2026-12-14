module programs.failure_rejected_syntax.fails_condition

enum Problem {
    bad,
}

function with_result(value: Int64) -> Int64 effects { fails<Problem> }
fails { Problem.bad when result > 0 }
{
    if value < 0 { fail Problem.bad }
    return value
}

function with_old(value: Int64) -> Int64 effects { fails<Problem> }
fails { Problem.bad when old(value) > 0 }
{
    if value < 0 { fail Problem.bad }
    return value
}

function without_lines(value: Int64) -> Int64 effects { fails<Problem> }
fails { }
{
    if value < 0 { fail Problem.bad }
    return value
}

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    return a
}
