module programs.quantifier_rejected.header_missing_in

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    let xs = [n, 2, 3]
    return count x of xs { true }
}
