module programs.prelude_local_names_shadow.parameter_named_get

function pick(get: List<Int64>, keys: Int64) -> Int64 effects { pure } {
    return get[keys]
}

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    return pick([n, 2], 1)
}
