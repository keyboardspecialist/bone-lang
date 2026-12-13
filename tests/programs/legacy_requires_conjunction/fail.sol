module programs.legacy_requires_conjunction.fail

public function launch() -> Int64 effects { pure } requires { true && true } {
    return 42
}

@entry

public function fail() -> Int64 effects { pure } requires { false } {
    return 42
}
