module programs.quantifier_in_requires_and_ensures

// The average of positive scores.
function average(scores: List<Int64>) -> Int64
effects { pure }
requires {
    length(scores) > 0
    all s in scores { s > 0 }
}
ensures {
    any s in scores { s <= result }
    any s in scores { s >= result }
}
{
    return (sum s in scores { s }) / length(scores)
}

// A deliberately wrong maximum: it skips the last element.
function careless_max(xs: List<Int64>) -> Int64
effects { pure }
requires { length(xs) > 0 }
ensures {
    all x in xs { x <= result }
    any x in xs { x == result }
}
{
    var best = xs[0]
    for i in 0 .. length(xs) - 1 {
        if xs[i] > best { best = xs[i] }
    }
    return best
}

// Positions where xs holds value.
function positions(xs: List<Int64>, value: Int64) -> List<Int64>
effects { pure }
ensures {
    length(result) == count x in xs { x == value }
    all p in result { xs[p] == value }
    all i in 1 .. length(result) { result[i - 1] < result[i] }
}
{
    var out: List<Int64> = []
    for i in 0 .. length(xs) {
        if xs[i] == value { out += [i] }
    }
    return out
}

/// The value main prints.
public function launch(scenario: Int64, n: Int64) -> Int64 effects { pure } {
    if scenario == 0 { return average([n, 10, 20]) }
    if scenario == 1 { return careless_max([1, n, 3]) }
    if scenario == 2 { return length(positions([n, 1, n, 2, n], 1)) }
    let none: List<Int64> = []
    return average(none)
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
