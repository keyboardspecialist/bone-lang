module programs.legacy_call_nullary_helper

function helper() -> Int64 effects { pure } {
    return 7
}

@entry
public function launch() -> Int64 effects { pure } {
    return helper()
}
