module programs.call_unit_function

function ignore(value: Int64) -> () effects { pure } {
    let unused = value
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    let nothing = ignore(a)
    ignore(b)
    if nothing == () { return a + b } else { return 0 }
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
