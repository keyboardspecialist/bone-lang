module programs.failure_test_declarations

enum ParseError {
    empty,
    bad_digit(position: Int64),
}

record Mismatch {
    expected: Int64,
    actual: Int64,
}

function digit(code: Int64) -> Int64 effects { fails<ParseError> } {
    if code < 0 { fail ParseError.empty }
    if code > 9 { fail ParseError.bad_digit(code) }
    return code
}

function number(tens: Int64, ones: Int64) -> Int64 effects { fails<ParseError> } {
    return try digit(tens) * 10 + try digit(ones)
}

test "parses" try number(4, 2) == 42

test "failure is a failed test" try number(4, 12) == 42

test "recovered failure" try number(0 - 1, 2) recover {
    empty => 0 - 1
    bad_digit(position) => 0 - 2
} == 0 - 1

test "recovered into false" try number(4, 12) recover {
    empty => 0 - 1
    bad_digit(position) => position
} == 13

test "block body recovers" {
    let value = try number(7, 99) recover {
        bad_digit(position) => position
        empty => 0
    }
    value == 99
}

test "fail in a test body" {
    let value = try number(3, 5)
    if value != 36 { fail Mismatch { expected = 36, actual = value } }
    true
}

test "fail with text in a test body" {
    fail "not written yet"
}

test "fail not reached" {
    let value = try number(3, 6)
    if value != 36 { fail Mismatch { expected = 36, actual = value } }
    true
}
