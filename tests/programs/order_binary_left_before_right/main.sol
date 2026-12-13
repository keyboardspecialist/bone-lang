module programs.order_binary_left_before_right

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return 100 / a + 100 / b
}
