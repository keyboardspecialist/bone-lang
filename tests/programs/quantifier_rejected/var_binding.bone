module programs.quantifier_rejected.var_binding

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    let xs = [n, 2, 3]
    return sum x in xs { {
        var y = x
        y
    } }
}
