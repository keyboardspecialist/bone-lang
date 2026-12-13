module programs.legacy_requires_bool_parameter.main

function forward(predicate: Bool) -> Int64 effects { pure } requires {
    true && predicate
} {
    return 42
}

@entry
public function launch() -> Int64 effects { pure } {
    return forward(true)
}

public function failing() -> Int64 effects { pure } {
    return forward(false)
}
