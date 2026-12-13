module programs.failure_rejected_syntax.fail_in_predicate

enum Problem {
    bad,
}

type Positive = refined Int64 where if self > 0 { true } else { fail Problem.bad }

function checked(value: Int64) -> Int64 effects { fails<Problem> }
requires { if value > 0 { true } else { fail Problem.bad } }
ensures { if result > 0 { true } else { fail Problem.bad } }
fails { bad when if value < 0 { true } else { fail Problem.bad } }
{
    if value < 0 { fail Problem.bad }
    return value
}

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    return a
}
