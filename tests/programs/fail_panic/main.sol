module programs.fail_panic

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { panic } {
    if a > b { panic "left operand is larger" } else { () }
    return b - a
}
