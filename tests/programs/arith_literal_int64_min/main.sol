module programs.arith_literal_int64_min

type Lowest = refined Int64 where self == -9223372036854775808

function above_minimum(value: Int64) -> Int64 effects { pure }
requires { value > -9223372036854775808 }
ensures { result != -9223372036854775808 }
{
    return value - 1
}

function negate(value: Int64) -> Int64 effects { pure } {
    return -value
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    let minimum = -9223372036854775808
    let separated = - 9_223_372_036_854_775_808
    let lowest = Lowest(-9223372036854775808)
    if minimum != separated || minimum != -9223372036854775807 - 1 { return 1 }
    if b == 1 { return negate(minimum) }
    if b == 2 { return above_minimum(minimum) }
    if b == 3 { return above_minimum(a) }
    return minimum + a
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
