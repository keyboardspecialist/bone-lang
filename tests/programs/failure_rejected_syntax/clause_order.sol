module programs.failure_rejected_syntax.clause_order

enum Problem {
    bad,
}

function fails_before_ensures(value: Int64) -> Int64 effects { fails<Problem> }
fails { bad when value < 0 }
ensures { result == value }
{
    if value < 0 { fail Problem.bad }
    return value
}

function fails_twice(value: Int64) -> Int64 effects { fails<Problem> }
fails { bad when value < 0 }
fails { bad }
{
    if value < 0 { fail Problem.bad }
    return value
}

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    return a
}
