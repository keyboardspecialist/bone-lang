module programs.option_builtins_removed

function absent() -> Option<Int64> effects { pure } {
    return none
}

function present(value: Int64) -> Option<Int64> effects { pure } {
    return some(value)
}

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    return a
}
