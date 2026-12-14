module programs.call_mutual_recursion

function is_even(value: Int64) -> Bool effects { pure } decreases { value } {
    if value == 0 { return true } else { return is_odd(value - 1) }
}

function is_odd(value: Int64) -> Bool effects { pure } decreases { value } {
    if value == 0 { return false } else { return is_even(value - 1) }
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    if is_even(a) { return 1 + b } else { return 0 + b }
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
