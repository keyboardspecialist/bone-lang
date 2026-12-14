module programs.quantifier_rejected.range_bound_not_int

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    return count i in 0 .. "ten" { true }
}
