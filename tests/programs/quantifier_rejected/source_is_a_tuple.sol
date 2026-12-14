module programs.quantifier_rejected.source_is_a_tuple

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    return count x in (n, n) { true }
}
