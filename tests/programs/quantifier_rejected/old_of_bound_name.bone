module programs.quantifier_rejected.old_of_bound_name

function bump(xs: inout List<Int64>) -> () effects { pure }
ensures { all i in 0 .. length(xs) { xs[i] == old(xs[i]) + 1 } }
{
    for i in 0 .. length(xs) { xs[i] += 1 }
}

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    var xs = [n]
    bump(inout xs)
    return xs[0]
}
