module programs.quantifier_rejected.failing_call_recovered_inside

enum Problem {
    bad,
}

function checked(x: Int64) -> Int64 effects { fails<Problem> } {
    if x < 0 { fail Problem.bad }
    return x
}

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    let xs = [n, 2, 3]
    return sum x in xs { try checked(x) recover { bad => 0 } }
}
