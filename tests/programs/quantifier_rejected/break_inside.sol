module programs.quantifier_rejected.break_inside

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    let xs = [n, 2, 3]
    var t = 0
    for y in xs {
        t += sum x in xs { if x > y { break } else { x } }
    }
    return t
}
