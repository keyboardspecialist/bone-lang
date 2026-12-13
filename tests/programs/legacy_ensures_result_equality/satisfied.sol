module programs.legacy_ensures_result_equality.satisfied

@entry
public function launch() -> Int64 effects { pure } ensures { result == 42 } {
    return 42
}
