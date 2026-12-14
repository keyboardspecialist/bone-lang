module programs.call_bool_parameters

function select(greater: Bool, equal: Bool, left: Int64, right: Int64) -> Int64 effects { pure } {
    if equal { return 0 } else { () }
    if greater { return left } else { return right }
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return select(a > b, a == b, a, b)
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
