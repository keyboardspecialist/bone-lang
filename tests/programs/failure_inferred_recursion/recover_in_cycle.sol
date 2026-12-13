module programs.failure_inferred_recursion_recover_in_cycle

enum ParityError {
    odd_bottom,
}

function is_even(value: Int64) -> Bool {
    if value == 0 { return true }
    if value == 1 { fail ParityError.odd_bottom }
    return try is_odd(value - 1)
}

function is_odd(value: Int64) -> Bool {
    if value == 0 { return false }
    return try is_even(value - 1) recover { odd_bottom => false }
}

function check(value: Int64) -> Int64 effects { pure } {
    let even = try is_even(value) recover { odd_bottom => { return 0 - 1 } }
    if even { return 1 }
    return 0
}

@entry
public function launch(value: Int64) -> Int64 effects { fails<ParityError> } {
    if try is_odd(value) { return 2 }
    return check(value)
}
