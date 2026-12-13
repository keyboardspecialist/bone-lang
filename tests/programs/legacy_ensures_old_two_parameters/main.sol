module programs.legacy_ensures_old_two_parameters

function checked(first: Int64, second: Int64) -> Int64 effects { pure }
ensures { result == old(first) - old(second) } {
    return first - second
}

@entry
public function launch() -> Int64 effects { pure } {
    return checked(50, 8)
}
