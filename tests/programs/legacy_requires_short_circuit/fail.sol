module programs.legacy_requires_short_circuit.fail

public function launch() -> Int64 effects { pure } requires { true || (1 / 0 > 0) } {
    return 42
}

@entry

public function fail() -> Int64 effects { pure } requires { false } {
    return 42
}
