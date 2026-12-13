module programs.legacy_requires_bool_parameter.failing

function forward(predicate: Bool) -> Int64 effects { pure } requires {
    true && predicate
} {
    return 42
}

public function launch() -> Int64 effects { pure } {
    return forward(true)
}

@entry

public function failing() -> Int64 effects { pure } {
    return forward(false)
}
