module programs.record_copies_are_independent

record Cell {
    value: Int64,
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var original = Cell { value = a }
    var copy = original
    copy.value += b
    original.value *= 2
    return original.value * 1000 + copy.value
}
