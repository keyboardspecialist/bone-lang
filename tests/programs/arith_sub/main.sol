module programs.arith_sub

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return a - b
}
