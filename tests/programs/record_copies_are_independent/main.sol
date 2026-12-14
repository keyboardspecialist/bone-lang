module programs.record_copies_are_independent

record Cell {
    value: Int64,
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var original = Cell { value = a }
    var copy = original
    copy.value += b
    original.value *= 2
    return original.value * 1000 + copy.value
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, a: Int64, b: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(a, b)) + "\n")
    return 0
}
