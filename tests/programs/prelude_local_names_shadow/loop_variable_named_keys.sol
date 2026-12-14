module programs.prelude_local_names_shadow.loop_variable_named_keys

/// The value main prints.
public function launch(n: Int64) -> Int64 effects { pure } {
    let m = ["a": n]
    var total = 0
    for keys in [1, 2] {
        total += keys
    }
    return total + length(keys(m))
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
