module programs.legacy_requires_short_circuit.main

@entry
public function launch() -> Int64 effects { pure } requires { true || (1 / 0 > 0) } {
    return 42
}

public function failing() -> Int64 effects { pure } requires { false } {
    return 42
}
