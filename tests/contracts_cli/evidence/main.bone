module evidence.main

/// The larger of two numbers.
public function larger(a: Int64, b: Int64) -> Int64
effects { pure }
ensures {
    result >= a
    result >= b
}
{
    if a > b {
        return a
    }
    return b
}

/// Claims a positive result, which it does not keep for zero.
public function magnitude(value: Int64) -> Int64
effects { pure }
requires { value > -1000 && value < 1000 }
ensures { result > 0 }
{
    if value < 0 {
        return 0 - value
    }
    return value
}

/// No contract: no evidence line.
public function twice(value: Int64) -> Int64 effects { pure } {
    return value * 2
}

test "the larger of two" larger(2, 3) == 3
