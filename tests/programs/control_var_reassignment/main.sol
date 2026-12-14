module programs.control_var_reassignment

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var value = a
    var previous = 0
    var steps = 0
    while steps < b decreases { b - steps } {
        let next = value + previous
        previous = value
        value = next
        steps += 1
    }
    return value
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
