module programs.legacy_call_two_levels

function leaf() -> Int64 effects { pure } {
    return 19
}

function middle() -> Int64 effects { pure } {
    return leaf()
}

@entry
public function launch() -> Int64 effects { pure } {
    return middle()
}
