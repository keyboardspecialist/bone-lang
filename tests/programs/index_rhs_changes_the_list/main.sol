module programs.index_rhs_changes_the_list

// A right-hand side or an index expression that changes the list being
// assigned into. p op= e reads p before e runs, so the result is old p op e;
// the place is checked again when it is written.

/// The value main prints.
public function launch(which: Int64, a: Int64) -> Int64 effects { pure } {
    var xs = [1, 2, 3]
    if which == 0 {
        // The old element plus a, although the block overwrote it.
        xs[0] += {
            xs[0] = 100
            a
        }
        return xs[0] * 10 + length(xs)
    }
    if which == 1 {
        // The index block appends first; the write goes to the longer list.
        xs[{
            xs += [9]
            a
        }] = 5
        return xs[0] * 1000 + xs[3] * 10 + length(xs)
    }
    if which == 2 {
        // The value shrinks the list: the index was in range when read but
        // not when written.
        xs[2] += {
            xs = [a]
            1
        }
        return xs[0]
    }
    if which == 3 {
        // Plain assignment checks the place only after the value: the
        // value made index 3 valid.
        xs[3] = {
            xs += [0]
            a
        }
        return xs[3] * 10 + length(xs)
    }
    // A nested place whose row is replaced by the value.
    var grid = [[1, 2], [3, 4]]
    grid[1][1] *= {
        grid[1] = [a]
        10
    }
    return grid[1][1]
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, which: Int64, a: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(which, a)) + "\n")
    return 0
}
