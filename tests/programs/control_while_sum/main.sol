module programs.control_while_sum

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var index = 0
    var total = 0
    while index < a decreases { a - index } {
        index += 1
        total += index * b
    }
    return total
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
