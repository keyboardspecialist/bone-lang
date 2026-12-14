module programs.quantifier_rejected.compound_assignment

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    var total = 0
    let xs = [n, 2, 3]
    let s = sum x in xs { { total += x
        x } }
    return total
}
