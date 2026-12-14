module programs.quantifier_rejected.all_body_not_bool

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    let xs = [n, 2, 3]
    if all x in xs { x } { return 1 }
    return 0
}
