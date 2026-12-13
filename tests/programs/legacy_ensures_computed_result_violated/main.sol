module programs.legacy_ensures_computed_result_violated

@entry
public function launch() -> Int64 effects { pure } ensures { result == 42 } {
    let value = 40
    return value + 1
}
