module programs.quantifier_rejected.inout_argument_call

function bump(x: inout Int64) -> Int64 effects { pure } {
    x += 1
    return x
}

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    var k = 0
    let xs = [n, 2, 3]
    return count x in xs { bump(inout k) > x }
}
