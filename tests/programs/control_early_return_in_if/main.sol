module programs.control_early_return_in_if

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    if a > b {
        if a > 100 { return 3 } else { () }
        return 2
    } else {
        ()
    }
    return 1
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
