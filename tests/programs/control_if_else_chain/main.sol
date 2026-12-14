module programs.control_if_else_chain

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    if a < 0 {
        return 0 - 1
    } else if a == 0 {
        return 0
    } else if a < b {
        return 1
    } else {
        return 2
    }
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
