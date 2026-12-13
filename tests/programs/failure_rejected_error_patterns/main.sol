module programs.failure_rejected_error_patterns

enum ParseError {
    empty,
}

enum RangeError {
    too_large,
}

enum StockError {
    empty,
}

function parse(value: Int64) -> Int64 effects { fails<ParseError> } {
    if value == 0 { fail ParseError.empty }
    return value
}

function both(value: Int64) -> Int64 effects { fails<ParseError>, fails<RangeError> } {
    if value > 100 { fail RangeError.too_large }
    return try parse(value)
}

function fits_none(value: Int64) -> Int64 effects { pure } {
    return try parse(value) recover {
        empty => 0
        too_large => 1
    }
}

function wildcard_of_two(value: Int64) -> Int64 effects { pure } {
    return try both(value) recover {
        _ => 0
    }
}

function stock(value: Int64) -> Int64 effects { fails<ParseError>, fails<StockError> } {
    if value < 0 { fail StockError.empty }
    return try parse(value)
}

function fits_two(value: Int64) -> Int64 effects { pure } {
    return try stock(value) recover {
        empty => 0
        ParseError => 1
        StockError => 2
    }
}

function never_fails(value: Int64) -> Int64 effects { pure }
fails { Int64 }
{
    return value
}

function undeclared_line(value: Int64) -> Int64 effects { fails<ParseError> }
fails {
    empty when value == 0
    too_large when value > 100
    RangeError
}
{
    return try parse(value)
}

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    return a
}
