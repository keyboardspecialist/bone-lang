module programs.quantifier_short_circuit

// xs holds a 0 at position zero_at; every body divides by the element, or
// indexes probe at the element, so reaching that element is a defect.
function zeros_at(zero_at: Int64) -> List<Int64> effects { pure } {
    var xs: List<Int64> = []
    for i in 0 .. 5 {
        if i == zero_at { xs += [0] } else { xs += [i + 1] }
    }
    return xs
}

/// The value main prints.
public function launch(scenario: Int64, zero_at: Int64) -> Int64 effects { pure } {
    let xs = zeros_at(zero_at)
    let probe = [10, 20, 30]
    // all stops at the first false: 100 / 4 at position 3.
    if scenario == 0 {
        if all x in xs { 100 / x > 30 } { return 1 }
        return 0
    }
    // any stops at the first true: 100 / 3 at position 2.
    if scenario == 1 {
        if any x in xs { 100 / x == 33 } { return 1 }
        return 0
    }
    // The same over a map, keyed by position.
    if scenario == 2 {
        var m: Map<Int64, Int64> = [:]
        for i in 0 .. length(xs) { m[i] = xs[i] }
        if any (k, v) in m { k * 100 / v == 66 } { return 1 }
        return 0
    }
    // And over a range, indexing a short list.
    if scenario == 3 {
        if all i in 0 .. 10 { probe[i] < 20 } { return 1 }
        return 0
    }
    if scenario == 4 {
        if any i in 0 .. 10 { probe[i] == zero_at } { return 1 }
        return 0
    }
    // count and sum visit everything: a zero anywhere is reached.
    if scenario == 5 {
        return count x in xs { 100 / x > 30 }
    }
    if scenario == 6 {
        return sum x in xs { 60 / x }
    }
    // && and || still short-circuit around quantifiers.
    if scenario == 7 {
        if zero_at < 0 || all x in xs { 100 / x > 0 } { return 1 }
        return 0
    }
    return -1
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, scenario: Int64, zero_at: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(scenario, zero_at)) + "\n")
    return 0
}
