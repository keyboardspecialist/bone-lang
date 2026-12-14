module programs.quantifier_rejected.range_named_as_pair

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    return count (a, b) in 0 .. n { true }
}
