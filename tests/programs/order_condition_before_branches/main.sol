module programs.order_condition_before_branches

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    if 100 / a > 0 { return 100 / b } else { return 0 - 100 / b }
}
