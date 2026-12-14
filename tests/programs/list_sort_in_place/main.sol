module programs.list_sort_in_place

// Insertion sort through an inout list, then binary search, with the sorted
// order and the kept original checked by contracts.

function sorted(xs: List<Int64>) -> Bool effects { pure } {
    return all i in 1 .. length(xs) { xs[i - 1] <= xs[i] }
}

function sort(xs: inout List<Int64>) -> () effects { pure }
ensures {
    sorted(xs)
    length(xs) == length(old(xs))
    all x in old(xs) { (count y in xs { y == x }) == (count y in old(xs) { y == x }) }
}
{
    for i in 1 .. length(xs) {
        let value = xs[i]
        var j = i
        while j > 0 && xs[j - 1] > value decreases { j } {
            xs[j] = xs[j - 1]
            j -= 1
        }
        xs[j] = value
    }
}

// The index of wanted in a sorted list, or -1.
function search(xs: List<Int64>, wanted: Int64) -> Int64 effects { pure }
requires { sorted(xs) }
ensures { result == -1 || xs[result] == wanted }
{
    var low = 0
    var high = length(xs)
    while low < high decreases { high - low } {
        let middle = low + (high - low) / 2
        if xs[middle] == wanted { return middle }
        if xs[middle] < wanted { low = middle + 1 } else { high = middle }
    }
    return -1
}

/// The value main prints.
public function launch(n: Int64, wanted: Int64) -> Int64 effects { pure } {
    var xs: List<Int64> = []
    var value = 17
    for _ in 0 .. n {
        value = (value * 31 + 7) % 97
        xs += [value - 48]
    }
    let original = xs
    sort(xs)
    var check = 0
    for x in xs { check = (check * 3 + x) % 1000003 }
    let position = search(xs, wanted)
    if original == xs && n > 1 { return -1 }
    return check * 1000 + position
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, n: Int64, wanted: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(n, wanted)) + "\n")
    return 0
}
