module programs.failure_inferred_recursion

enum ParityError {
    odd_bottom,
}

function is_even(value: Int64) -> Bool decreases { value } {
    if value == 0 { return true }
    if value == 1 { fail ParityError.odd_bottom }
    return try is_odd(value - 1)
}

function is_odd(value: Int64) -> Bool decreases { value } {
    if value == 0 { return false }
    return try is_even(value - 1)
}

function check(value: Int64) -> Int64 effects { pure } {
    let even = try is_even(value) recover { odd_bottom => { return 0 - 1 } }
    if even { return 1 }
    return 0
}

/// The value main prints.
public function launch(mode: Int64, value: Int64) -> Int64 effects { fails<ParityError> } {
    if mode == 1 {
        if try is_odd(value) { return 1 }
        return 0
    }
    return check(value)
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, mode: Int64, value: Int64) -> Int64
effects { console.write<console>, fails<ParityError> } {
    console.write(to_text(try launch(mode, value)) + "\n")
    return 0
}
