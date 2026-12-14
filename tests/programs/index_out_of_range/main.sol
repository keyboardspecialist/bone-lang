module programs.index_out_of_range

// Every way of indexing outside a list stops the program with
// SOL-RUNTIME-INDEX-OUT-OF-RANGE at the indexing expression.

record Row { cells: List<Int64> }

/// The value main prints.
public function launch(which: Int64, index: Int64) -> Int64 effects { pure } {
    var xs = [10, 20, 30]
    let empty: List<Int64> = []
    var grid = [[1, 2], [3]]
    var row = Row { cells = [7] }
    if which == 0 { return xs[index] }
    if which == 1 { return empty[index] }
    if which == 2 {
        xs[index] = 99
        return xs[0] + xs[1] + xs[2]
    }
    if which == 3 {
        xs[index] += 1
        return xs[0] + xs[1] + xs[2]
    }
    if which == 4 { return grid[1][index] }
    if which == 5 {
        grid[index][0] = 5
        return grid[0][0]
    }
    if which == 6 {
        row.cells[index] -= 1
        return row.cells[0]
    }
    // The outer index is checked before the inner one is used.
    return grid[index][index]
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, which: Int64, index: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(which, index)) + "\n")
    return 0
}
