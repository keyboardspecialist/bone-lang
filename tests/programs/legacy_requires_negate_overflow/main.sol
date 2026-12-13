module programs.legacy_requires_negate_overflow.main

@entry
public function launch() -> Int64 effects { pure } requires { -1 < 0 } {
    return 42
}

public function failing() -> Int64 effects { pure } requires { -(-9223372036854775807 - 1) > 0 } {
    return 42
}
