module programs.control_while_condition_failure

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var index = 0
    while 100 / (a - index) > 0 decreases { a - index } {
        index += 1
    }
    return index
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
