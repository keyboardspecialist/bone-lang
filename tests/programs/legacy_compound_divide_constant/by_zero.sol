module programs.legacy_compound_divide_constant.by_zero

@entry
public function launch() -> Int64 effects { pure } {
    var value = 8
    value /= 0
    return value
}
