module programs.prelude_local_names_shadow.list_variable_named_length_indexed

/// The value main prints.
public function launch(n: Int64) -> Int64 effects { pure } {
    let length = [n, 2 * n]
    return length[1]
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
