module programs.bool_not

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    let positive = a > 0
    if !positive { return 0 } else { return 1 }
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
