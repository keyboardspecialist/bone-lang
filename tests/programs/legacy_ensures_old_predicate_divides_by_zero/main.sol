module programs.legacy_ensures_old_predicate_divides_by_zero

function checked(value: Int64) -> Int64 effects { pure }
ensures { result == old(value) / 0 } {
    return value
}

@entry
public function launch() -> Int64 effects { pure } {
    return checked(42)
}
