module programs.legacy_compound_divide_constant.quotient

@entry
public function launch() -> Int64 effects { pure } {
    var value = 8
    value /= 2
    return value
}
