module programs.legacy_ensures_old_violated

function checked(value: Int64) -> Int64 effects { pure }
ensures { result == old(value) } {
    return value + 1
}

@entry
public function launch() -> Int64 effects { pure } {
    return checked(41)
}
