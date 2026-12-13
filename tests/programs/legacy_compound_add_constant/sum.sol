module programs.legacy_compound_add_constant.sum

@entry
public function launch() -> Int64 effects { pure } {
    var value = 40
    value += 2
    return value
}
