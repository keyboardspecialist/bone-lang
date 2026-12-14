module programs.prelude_own_declarations_win.own_generic_length

function length<T>(items: List<T>) -> Int64 effects { pure } {
    return 1000
}

/// The value main prints.
public function launch(n: Int64) -> Int64 effects { pure } {
    return length([n, n, n])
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
