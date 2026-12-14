module programs.list_aliasing_snapshots

// Many snapshots of one growing list, then every snapshot changed: each
// keeps its own elements. The result is a checksum over all of them.

function total(xs: List<Int64>) -> Int64 effects { pure } {
    var sum = 0
    for x in xs { sum += x }
    return sum
}

// Zeroes its own copy; the caller's list is untouched.
function zeroed_total(xs: List<Int64>) -> Int64 effects { pure } {
    var mine = xs
    for i in 0 .. length(mine) { mine[i] = 0 }
    return total(mine)
}

/// The value main prints.
public function launch(n: Int64, every: Int64) -> Int64 effects { pure } {
    var xs: List<Int64> = []
    var snapshots: List<List<Int64>> = []
    for i in 0 .. n {
        xs += [i]
        if i % every == 0 { snapshots += [xs] }
        xs[0] += 1
    }
    var check = 0
    for snapshot in snapshots {
        check = (check * 31 + total(snapshot) + zeroed_total(snapshot)) % 1000000007
    }
    for i in 0 .. length(snapshots) { snapshots[i][0] = -1 }
    var grid = snapshots
    for r in 0 .. length(grid) { grid[r] += [r] }
    check = (check + total(snapshots[length(snapshots) - 1]) + total(grid[0])) % 1000000007
    return check * 1000 + total(xs) % 1000
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, n: Int64, every: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(n, every)) + "\n")
    return 0
}
