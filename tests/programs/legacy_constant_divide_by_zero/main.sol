module programs.legacy_constant_divide_by_zero

@entry
public function launch() -> Int64 effects { pure } {
    return 8 / 0
}
