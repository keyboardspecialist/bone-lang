module programs.legacy_call_discarded_result

function helper() -> Int64 effects { pure } {
    return 23
}

@entry
public function launch() -> Int64 effects { pure } {
    helper()
    return helper()
}
