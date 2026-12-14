module programs.quantifier_nested

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

function yes(b: Bool) -> Text effects { pure } {
    if b { return "true" }
    return "false"
}

function evens(limit: Int64) -> List<Int64> effects { pure } {
    var out: List<Int64> = []
    for i in 0 .. limit {
        if i % 2 == 0 { out += [i] }
    }
    return out
}

function is_prime(n: Int64) -> Bool effects { pure } {
    return n >= 2 && all d in 2 .. n { d * d > n || n % d != 0 }
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    let grid = [[1, 2, 3], [4, 5, 6], [7, 8, 9]]
    console.write("pairs summing to 10: " + to_text(sum row in grid { sum x in row { count other in grid[2] { x + other == 10 } } }) + "\n")
    console.write("every row has an even: " + yes(all row in grid { any x in row { x % 2 == 0 } }) + "\n")
    console.write("some column all odd: " + yes(any c in 0 .. 3 { all r in 0 .. 3 { grid[r][c] % 2 == 1 } }) + "\n")
    console.write("primes below 30: " + to_text(count n in 0 .. 30 { is_prime(n) }) + "\n")
    console.write("primes below 30 inline: " + to_text(count n in 2 .. 30 { all d in 2 .. n { n % d != 0 } }) + "\n")
    // Quantifiers inside the source of another quantifier.
    console.write("source is a call: " + to_text(sum x in evens(sum i in 0 .. 5 { i }) { x }) + "\n")
    console.write("range bounds are quantifiers: " + to_text(count i in (count x in [1, 2, 3] { x > 1 }) .. (sum x in [1, 2, 3] { x }) { true }) + "\n")
    console.write("literal source: " + to_text(sum x in [sum y in [1, 2] { y }, count y in [1, 2] { y > 5 }, 4] { x }) + "\n")
    let table = ["a": [1, 2], "b": [], "c": [3]]
    console.write("map of lists: " + to_text(sum (_, values) in table { sum v in values { v } })
        + " " + yes(any (key, values) in table { all v in values { v > 100 } })
        + " " + to_text(count (key, values) in table { length(values) == count v in values { v > 0 } }) + "\n")
    // The same name bound by an inner quantifier shadows the outer one.
    console.write("shadowing: " + to_text(sum x in [1, 2] { sum x in [10, 20] { x } }) + "\n")
}
