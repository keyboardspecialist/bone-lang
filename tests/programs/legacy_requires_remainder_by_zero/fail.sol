module programs.legacy_requires_remainder_by_zero.fail

public function launch() -> Int64 effects { pure } requires { 7 % 2 > 0 } {
    return 42
}

@entry

public function fail() -> Int64 effects { pure } requires { 1 % 0 > 0 } {
    return 42
}
