module programs.prelude_local_names_shadow.parameter_named_get

function pick(get: List<Int64>, keys: Int64) -> Int64 effects { pure } {
    return get[keys]
}

/// The value main prints.
public function launch(n: Int64) -> Int64 effects { pure } {
    return pick([n, 2], 1)
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, n: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(n)) + "\n")
    return 0
}
