module programs.quantifier_rejected.panic_inside

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    let xs = [n, 2, 3]
    return sum x in xs { if x > 2 { panic("big") } else { x } }
}
