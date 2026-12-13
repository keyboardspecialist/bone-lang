module programs.legacy_requires_parameter_disjunction.main

function forward(value: Int64) -> Int64 effects { pure } requires {
    value > 0 || value < 0
} {
    return value
}

@entry
public function launch() -> Int64 effects { pure } {
    return forward(42)
}

public function failing() -> Int64 effects { pure } {
    return forward(0)
}
