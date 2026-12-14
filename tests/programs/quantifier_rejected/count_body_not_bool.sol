module programs.quantifier_rejected.count_body_not_bool

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    let xs = [n, 2, 3]
    return count x in xs { x + 1 }
}
