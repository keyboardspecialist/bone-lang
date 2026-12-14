module programs.quantifier_ensures_with_old

// Adds by to every element.
function shifted(values: inout List<Int64>, by: Int64) -> ()
effects { pure }
ensures {
    length(values) == length(old(values))
    all i in 0 .. length(values) { values[i] == old(values)[i] + by }
}
{
    for i in 0 .. length(values) { values[i] += by }
}

// A deliberately wrong version that forgets the first element when by is large.
function sloppy_shifted(values: inout List<Int64>, by: Int64) -> ()
effects { pure }
ensures { all i in 0 .. length(values) { values[i] == old(values)[i] + by } }
{
    for i in 0 .. length(values) {
        if i > 0 || by < 100 { values[i] += by }
    }
}

// Raises every price in the map; keys and their order stay.
function raised(prices: inout Map<Text, Int64>, percent: Int64) -> ()
effects { pure }
requires { all (_, p) in prices { p >= 0 } }
ensures {
    keys(prices) == keys(old(prices))
    all (item, p) in prices { p == old(prices)[item] + old(prices)[item] * percent / 100 }
    all (item, p) in old(prices) { prices[item] >= p || percent < 0 }
}
{
    for (item, p) in prices { prices[item] = p + p * percent / 100 }
}

// result is the old length; afterwards the list is empty.
function drained(values: inout List<Int64>) -> Int64
effects { pure }
ensures {
    result == length(old(values))
    result == sum _ in old(values) { 1 }
    length(values) == 0
}
{
    let n = length(values)
    values = []
    return n
}

/// The value main prints.
public function launch(scenario: Int64, n: Int64) -> Int64 effects { pure } {
    var xs = [1, 2, 3]
    if scenario == 0 {
        shifted(xs, n)
        return xs[0] * 100 + xs[2]
    }
    if scenario == 1 {
        sloppy_shifted(xs, n)
        return xs[0] * 100 + xs[2]
    }
    if scenario == 2 {
        var prices = ["tea": 200, "cake": n]
        raised(prices, 10)
        return prices["tea"] * 1000 + prices["cake"]
    }
    return drained(xs) * 10 + length(xs)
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
