module programs.failure_rejected_recover_typed.result_is_error_type

// The call returns Int64 and can also fail with Int64: an arm naming Int64 is ambiguous.
function code(value: Int64) -> Int64 effects { fails<Int64> } {
    if value < 0 { fail value * 2 }
    return value
}

function bound(value: Int64) -> Int64 effects { pure } {
    return try code(value) recover {
        number: Int64 => number + 1
    }
}

function bare(value: Int64) -> Int64 effects { pure } {
    return try code(value) recover {
        Int64 => 0
    }
}

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    return a
}
