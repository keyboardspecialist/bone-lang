module programs.legacy_ensures_old_difference.holds

function checked(first: Int64, second: Int64) -> Int64 effects { pure }
ensures { result == old(first) - old(second) } {
    if first > 0 { return first - second } else { return first / second }
}

@entry
public function launch() -> Int64 effects { pure } { return checked(50, 8) }
