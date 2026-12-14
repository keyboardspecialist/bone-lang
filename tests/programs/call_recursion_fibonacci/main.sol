module programs.call_recursion_fibonacci

function fibonacci(value: Int64) -> Int64 effects { pure } decreases { value } {
    if value < 2 { return value } else { return fibonacci(value - 1) + fibonacci(value - 2) }
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return fibonacci(a) + b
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
