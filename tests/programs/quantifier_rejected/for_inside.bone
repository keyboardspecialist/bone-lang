module programs.quantifier_rejected.for_inside

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    let xs = [n, 2, 3]
    return sum x in xs { {
        for y in xs { }
        x
    } }
}
