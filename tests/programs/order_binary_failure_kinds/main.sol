module programs.order_binary_failure_kinds

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return (a + 9223372036854775807) + 100 / b
}
