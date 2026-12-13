module programs.legacy_requires_remainder_by_zero.main

@entry
public function launch() -> Int64 effects { pure } requires { 7 % 2 > 0 } {
    return 42
}

public function failing() -> Int64 effects { pure } requires { 1 % 0 > 0 } {
    return 42
}
