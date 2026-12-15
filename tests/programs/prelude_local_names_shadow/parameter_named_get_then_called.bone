module programs.prelude_local_names_shadow.parameter_named_get_then_called

function pick(get: List<Int64>, i: Int64) -> Int64 effects { pure } {
    return match get(get, i) {
        some(v) => v
        none => 0
    }
}

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    return pick([n, 2], 1)
}
