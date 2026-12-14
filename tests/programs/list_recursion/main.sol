module programs.list_recursion

// Recursive functions that build, split and merge lists. Each level keeps
// its own copy of the list it was given.

function range_list(low: Int64, high: Int64) -> List<Int64> effects { pure }
requires { low <= high }
decreases { high - low }
{
    if low == high { return [] }
    return [low] + range_list(low + 1, high)
}

function take(xs: List<Int64>, start: Int64, end: Int64) -> List<Int64> effects { pure } {
    var out: List<Int64> = []
    for i in start .. end { out += [xs[i]] }
    return out
}

function merge(left: List<Int64>, right: List<Int64>) -> List<Int64> effects { pure }
ensures { length(result) == length(left) + length(right) }
{
    var out: List<Int64> = []
    var i = 0
    var j = 0
    while i < length(left) || j < length(right)
    decreases { length(left) + length(right) - i - j }
    {
        if j == length(right) || (i < length(left) && left[i] <= right[j]) {
            out += [left[i]]
            i += 1
        } else {
            out += [right[j]]
            j += 1
        }
    }
    return out
}

function sorted(xs: List<Int64>) -> List<Int64> effects { pure }
ensures {
    length(result) == length(xs)
    all i in 1 .. length(result) { result[i - 1] <= result[i] }
}
decreases { length(xs) }
{
    if length(xs) <= 1 { return xs }
    let middle = length(xs) / 2
    return merge(sorted(take(xs, 0, middle)), sorted(take(xs, middle, length(xs))))
}

// Changes its own copy at every level; the caller's levels are untouched.
function trail(xs: List<Int64>, depth: Int64) -> Int64 effects { pure }
decreases { depth }
{
    if depth <= 0 { return xs[0] }
    var mine = xs
    mine[0] += 1
    mine += [depth]
    let inner = trail(mine, depth - 1)
    return inner * 10 + xs[0] + length(xs)
}

/// The value main prints.
public function launch(n: Int64, seed: Int64) -> Int64 effects { pure } {
    var scrambled: List<Int64> = []
    var value = seed
    for x in range_list(0, n) {
        value = (value * 37 + 11) % 101
        scrambled += [value - x]
    }
    let ordered = sorted(scrambled)
    var check = 0
    for x in ordered { check = (check * 7 + x) % 1000003 }
    if n == 0 { return trail([1], 3) }
    return check * 100 + ordered[0] % 100
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, n: Int64, seed: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(n, seed)) + "\n")
    return 0
}
