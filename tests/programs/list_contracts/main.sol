module programs.list_contracts

// Contracts that talk about lists with length, indexing and ==.

function first(xs: List<Int64>) -> Int64 effects { pure }
requires { length(xs) > 0 }
ensures { result == xs[0] }
{
    return xs[0]
}

// Sets one element; everything else stays as it was.
function put(xs: inout List<Int64>, index: Int64, value: Int64) -> () effects { pure }
requires { index >= 0 && index < length(xs) }
ensures {
    length(xs) == length(old(xs))
    xs[index] == value
    all i in 0 .. length(xs) { i == index || xs[i] == old(xs)[i] }
}
{
    xs[index] = value
}

// Promises to keep the list as it was, but a bug changes it when told to.
function inspect(xs: List<Int64>, buggy: Bool) -> List<Int64> effects { pure }
ensures { result == xs }
{
    var out = xs
    if buggy { out[0] += 1 }
    return out
}

// || stops before the index when the list is empty.
function head_or_zero(xs: List<Int64>) -> Int64 effects { pure }
ensures { length(xs) == 0 || result == xs[0] }
{
    if length(xs) == 0 { return 0 }
    return xs[0]
}

// Without the guard the index in the postcondition is out of range for an
// empty list: a defect in the contract, not a contract violation.
function strict_head(xs: List<Int64>) -> Int64 effects { pure }
ensures { result == xs[0] }
{
    if length(xs) == 0 { return 0 }
    return xs[0]
}

/// The value main prints.
public function launch(which: Int64, value: Int64) -> Int64 effects { pure } {
    var xs = [10, 20, 30]
    let empty: List<Int64> = []
    if which == 0 { return first(xs) + value }
    if which == 1 { return first(empty) }
    if which == 2 {
        put(xs, value, 99)
        return xs[0] * 10000 + xs[1] * 100 + xs[2]
    }
    if which == 3 { return length(inspect(xs, value != 0)) }
    if which == 4 { return head_or_zero(empty) + head_or_zero(xs) }
    return strict_head(empty)
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, which: Int64, value: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(which, value)) + "\n")
    return 0
}
