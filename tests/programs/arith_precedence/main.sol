module programs.arith_precedence

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return a + b * 2 - (a - b) / 3 % 5
}
