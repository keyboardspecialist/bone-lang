module programs.legacy_call_two_levels_overflow

function leaf() -> Int64 effects { pure } {
    return 9223372036854775807 + 1
}

function middle() -> Int64 effects { pure } {
    return leaf()
}

@entry
public function launch() -> Int64 effects { pure } {
    return middle()
}
