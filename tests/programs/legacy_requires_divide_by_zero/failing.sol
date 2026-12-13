module programs.legacy_requires_divide_by_zero.failing

public function launch() -> Int64 effects { pure } requires { 6 / 2 > 0 } {
    return 42
}

@entry

public function failing() -> Int64 effects { pure } requires { 1 / 0 > 0 } {
    return 42
}
