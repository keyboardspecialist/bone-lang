module programs.failure_guard_order

enum PriceError {
    no_units,
    expensive(average: Int64),
}

enum Size {
    small,
    tiny,
}

// The second condition divides by units: it is only evaluated when units != 0.
function average(total: Int64, units: Int64) -> Int64
effects { fails<PriceError> }
requires { total >= 0 }
fails {
    PriceError.no_units when units == 0
    PriceError.expensive(total / units) when total / units > 100
}
{
    return total / units
}

// The same guards separated by a comma on one line.
function average_one_line(total: Int64, units: Int64) -> Int64
effects { fails<PriceError> }
fails { PriceError.no_units when units == 0, PriceError.expensive(total / units) when total / units > 100 }
{
    return total / units
}

// No earlier guard protects the division: with units == 0 it traps on entry.
function average_unprotected(total: Int64, units: Int64) -> Int64
effects { fails<PriceError> }
fails {
    PriceError.no_units when total < 0
    PriceError.expensive(total / units) when total / units > 100
}
{
    return total / units
}

// Both conditions hold for 1 and 2: the line written first wins.
function small_first(n: Int64) -> Int64
effects { fails<Size> }
fails {
    Size.small when n < 10
    Size.tiny when n < 3
}
{
    return n
}

function tiny_first(n: Int64) -> Int64
effects { fails<Size> }
fails {
    Size.tiny when n < 3
    Size.small when n < 10
}
{
    return n
}

function price_code(rule: Int64, total: Int64, units: Int64) -> Int64 effects { fails<PriceError> } {
    if rule == 1 { return try average(total, units) }
    if rule == 2 { return try average_one_line(total, units) }
    return try average_unprotected(total, units)
}

function recovered_price(rule: Int64, total: Int64, units: Int64) -> Int64 effects { pure } {
    return try price_code(rule, total, units) recover {
        no_units => 0 - 1
        expensive(average) => 0 - 2 - average
    }
}

function size_code(rule: Int64, n: Int64) -> Int64 effects { pure } {
    if rule == 4 {
        return try small_first(n) recover {
            small => 0 - 1
            tiny => 0 - 2
        }
    }
    return try tiny_first(n) recover {
        small => 0 - 1
        tiny => 0 - 2
    }
}

// rule 1, 2, 3: average of 1000 over `value` units (-1: no_units, -2 - average: expensive)
// rule 4, 5: size of `value` (-1: small, -2: tiny)
// rule 6: average of -5 over `value` units, which violates `requires`
/// The value main prints.
public function launch(rule: Int64, value: Int64) -> Int64 effects { pure } {
    if rule == 4 || rule == 5 { return size_code(rule, value) }
    if rule == 6 { return recovered_price(1, 0 - 5, value) }
    return recovered_price(rule, 1000, value)
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, rule: Int64, value: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(rule, value)) + "\n")
    return 0
}
