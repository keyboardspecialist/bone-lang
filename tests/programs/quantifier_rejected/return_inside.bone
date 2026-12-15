module programs.quantifier_rejected.return_inside

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    let xs = [n, 2, 3]
    return sum x in xs { if x > 2 { return 0 } else { x } }
}
