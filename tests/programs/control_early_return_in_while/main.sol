module programs.control_early_return_in_while

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var index = 0
    while index < a decreases { a - index } {
        if index * index >= b { return index } else { () }
        index += 1
    }
    return 0 - 1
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
