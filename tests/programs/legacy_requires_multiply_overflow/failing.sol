module programs.legacy_requires_multiply_overflow.failing

public function launch() -> Int64 effects { pure } requires { 2 * 3 > 0 } {
    return 42
}

@entry

public function failing() -> Int64 effects { pure } requires { 3037000500 * 3037000500 > 0 } {
    return 42
}
