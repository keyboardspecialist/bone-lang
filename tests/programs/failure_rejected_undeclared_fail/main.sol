module programs.failure_rejected_undeclared_fail

enum ParseError {
    empty,
}

enum RangeError {
    too_large,
}

function wrong_enum(value: Int64) -> Int64 effects { fails<ParseError> } {
    if value > 100 { fail RangeError.too_large }
    return value
}

function cannot_fail(value: Int64) -> Int64 effects { pure } {
    if value == 0 { fail ParseError.empty }
    return value
}

function wrong_scalar(value: Int64) -> Int64 effects { fails<Text> } {
    if value == 0 { fail 7 }
    return value
}

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    return a
}
