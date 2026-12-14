module programs.bool_and_evaluates_right_when_needed

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    if a > 0 && 10 / b > 1 { return 1 } else { return 0 }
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
