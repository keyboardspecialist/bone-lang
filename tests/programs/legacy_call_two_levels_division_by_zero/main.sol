module programs.legacy_call_two_levels_division_by_zero

function leaf() -> Int64 effects { pure } {
    return 8 / 0
}

function middle() -> Int64 effects { pure } {
    return leaf()
}

@entry
public function launch() -> Int64 effects { pure } {
    return middle()
}
