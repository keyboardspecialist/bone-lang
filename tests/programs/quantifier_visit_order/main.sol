module programs.quantifier_visit_order

// Each element is a divisor; position p of probe is read with index p.
// The first element that is a defect decides which defect is reported, so
// the order of visits is visible.
/// The value main prints.
public function launch(scenario: Int64, n: Int64) -> Int64 effects { pure } {
    let probe = [1, 2, 3]
    if scenario == 0 {
        // Element 1 divides by zero before element 2 indexes out of range.
        return sum x in [1, 0, 7] { 10 / x + probe[x - n] }
    }
    if scenario == 1 {
        // A map is visited in insertion order, not key order.
        var m = [5: 1, 1: 0]
        m[0] = 1
        return count (k, v) in m { 10 / v + probe[k] > 0 }
    }
    if scenario == 2 {
        // A range is visited upward.
        return sum i in 0 .. 5 { 100 / (i - n) }
    }
    // Both bounds are full expressions; the upper one is excluded.
    return sum i in probe[0] .. probe[2] + n { probe[i] }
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
