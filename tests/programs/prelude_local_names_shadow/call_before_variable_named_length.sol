module programs.prelude_local_names_shadow.call_before_variable_named_length

/// The value main prints.
public function launch(n: Int64) -> Int64 effects { pure } {
    let xs = [n, n]
    let before = length(xs)
    let length = 5
    return before * 10 + length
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
