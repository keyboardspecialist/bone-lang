module programs.quantifier_sum_overflow

/// The value main prints.
public function launch(scenario: Int64, n: Int64) -> Int64 effects { pure } {
    let big = 9223372036854775807
    if scenario == 0 {
        // n copies of big / 4: overflows from the fifth.
        return sum _ in 0 .. n { big / 4 }
    }
    if scenario == 1 {
        // Overflow in the middle even though the total would fit again.
        return sum x in [big, n, -big] { x }
    }
    if scenario == 2 {
        // Downward overflow.
        return sum x in [-big, -n] { x }
    }
    if scenario == 3 {
        // count cannot overflow, but the body arithmetic can.
        return count x in [n] { x * 2 > 0 }
    }
    return sum (k, v) in [1: big, 2: n] { v }
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, scenario: Int64, n: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(scenario, n)) + "\n")
    return 0
}
