module conformance.p42_scalar_compound_rhs_call

private function quotient(n: Int64) -> Int64 effects { pure } {
    return 4 / n
}

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    var total = 9223372036854775806
    total += quotient(n)
    return total
}
