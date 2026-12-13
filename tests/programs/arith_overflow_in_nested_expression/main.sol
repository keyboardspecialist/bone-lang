module programs.arith_overflow_in_nested_expression

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return (a + 1) * 2 + (b - 1) * 2
}
