module programs.record_field_order

record Pair {
    first: Int64,
    second: Int64,
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    let pair = Pair { second = 100 / a, first = 9223372036854775807 + b }
    return pair.first + pair.second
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
