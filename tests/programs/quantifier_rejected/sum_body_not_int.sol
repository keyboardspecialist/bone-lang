module programs.quantifier_rejected.sum_body_not_int

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    let xs = [n, 2, 3]
    return sum x in xs { x > 1 }
}
