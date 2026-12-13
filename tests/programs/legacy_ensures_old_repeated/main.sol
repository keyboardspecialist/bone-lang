module programs.legacy_ensures_old_repeated

function checked(value: Int64) -> Int64 effects { pure }
ensures { old(value) == old(value) && result == old(value) } {
    return value
}

@entry
public function launch() -> Int64 effects { pure } {
    return checked(42)
}
