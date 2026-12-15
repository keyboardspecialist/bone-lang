module programs.quantifier_rejected.fail_inside

enum Problem {
    bad,
}


function total(xs: List<Int64>) -> Int64 effects { fails<Problem> } {
    return sum x in xs { if x < 0 { fail Problem.bad } else { x } }
}

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    return try total([n]) recover { bad => 0 }
}
