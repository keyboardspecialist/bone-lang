module programs.fail_panic_in_callee

function checked(value: Int64) -> Int64 effects { panic } {
    if value < 0 { panic "negative value" } else { () }
    return value
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { panic } {
    return checked(checked(a) - b)
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, a: Int64, b: Int64) -> Int64
effects { console.write<console>, panic } {
    console.write(to_text(launch(a, b)) + "\n")
    return 0
}
