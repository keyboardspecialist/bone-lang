module programs.bool_and_evaluates_right_when_needed

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    if a > 0 && 10 / b > 1 { return 1 } else { return 0 }
}
