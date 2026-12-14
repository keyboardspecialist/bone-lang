module programs.quantifier_rejected.list_named_as_pair

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    let xs = [n, 2, 3]
    return count (a, b) in xs { true }
}
