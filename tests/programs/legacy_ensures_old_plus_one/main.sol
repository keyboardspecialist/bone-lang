module programs.legacy_ensures_old_plus_one

function checked(value: Int64) -> Int64 effects { pure } ensures { result == old(value) + 1 } {
    return value + 1
}

@entry
public function launch() -> Int64 effects { pure } {
    return checked(42)
}
