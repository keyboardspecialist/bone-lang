module programs.failure_rejected_undeclared_propagation

enum ParseError {
    empty,
}

enum RangeError {
    too_large,
}

function parse(value: Int64) -> Int64 effects { fails<ParseError> } {
    if value == 0 { fail ParseError.empty }
    return value
}

function bounded(value: Int64) -> Int64 effects { fails<RangeError> } {
    if value > 100 { fail RangeError.too_large }
    return value
}

function both(value: Int64) -> Int64 effects { fails<ParseError>, fails<RangeError> } {
    return try bounded(try parse(value))
}

public function other_error(value: Int64) -> Int64 effects { fails<RangeError> } {
    return try parse(value)
}

function declared_pure(value: Int64) -> Int64 effects { pure } {
    return try parse(value)
}

public function one_missing(value: Int64) -> Int64 effects { fails<ParseError> } {
    return try both(value)
}

function partly_recovered(value: Int64) -> Int64 effects { pure } {
    return try both(value) recover {
        empty => 0
    }
}

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    return a
}
