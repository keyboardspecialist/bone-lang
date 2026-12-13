module programs.legacy_requires_conjunction.failing

public function launch() -> Int64 effects { pure } requires { true && true } {
    return 42
}

@entry

public function failing() -> Int64 effects { pure } requires { false } {
    return 42
}
