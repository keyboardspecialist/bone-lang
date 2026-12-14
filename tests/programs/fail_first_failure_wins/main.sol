module programs.fail_first_failure_wins

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { panic } {
    let quotient = a / b
    panic "never reached when the division fails"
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
