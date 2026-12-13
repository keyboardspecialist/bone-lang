module programs.arith_neg_literal_min

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return -9223372036854775807 - 1 + a - b
}
