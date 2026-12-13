module programs.legacy_checked_add_then_divide

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return (a + 1) / b
}
