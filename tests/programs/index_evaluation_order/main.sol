module programs.index_evaluation_order

// In `p = e` the indexes of p run first, left to right, then e, then the
// place is checked and written. In `p op= e` the indexes run, the place is
// read, then e runs, then the place is written.

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

capability Configuration {
    function read(key: Text) -> Option<Text> effects { configuration.read<Self> }
}

function note(console: borrow capability Console, label: Text, value: Int64) -> Int64
effects { console.write<console> }
{
    console.write(label + " ")
    return value
}

function show(xs: List<Int64>) -> Text effects { pure } {
    var out = "["
    for i in 0 .. length(xs) {
        if i > 0 { out += "," }
        out += to_text(xs[i])
    }
    return out + "]"
}

@entry
public function launch(console: capability Console, configuration: capability Configuration) -> ()
effects { console.write<console>, configuration.read<configuration> }
{
    let mode = match configuration.read("mode") {
        some(text) => text
        none => "order"
    }
    var grid = [[1, 2], [3, 4]]
    if mode == "order" {
        grid[note(console, "row", 1)][note(console, "column", 0)] = note(console, "value", 30)
        console.write(show(grid[1]) + "\n")
        grid[note(console, "row", 0)][note(console, "column", 1)] += note(console, "value", 5)
        console.write(show(grid[0]) + "\n")
        let read = grid[note(console, "r1", 1)][note(console, "c1", 1)] - grid[note(console, "r2", 0)][note(console, "c2", 0)]
        console.write(to_text(read) + "\n")
        let joined = show(grid[note(console, "left", 0)] + grid[note(console, "right", 1)])
        console.write(joined + "\n")
    }
    // The value is computed before a bad place is noticed.
    if mode == "assign_bad_row" {
        grid[note(console, "row", 2)][note(console, "column", 0)] = note(console, "value", 1)
    }
    // A compound assignment checks the place before computing the value.
    if mode == "compound_bad_row" {
        grid[note(console, "row", 2)][note(console, "column", 0)] += note(console, "value", 1)
    }
    if mode == "compound_bad_column" {
        grid[note(console, "row", 0)][note(console, "column", 5)] += note(console, "value", 1)
    }
    // A defect in an index expression stops before the value runs.
    if mode == "index_divides_by_zero" {
        let zero = grid[0][0] - 1
        grid[note(console, "row", 0)][1 / zero] = note(console, "value", 1)
    }
    console.write("done\n")
}
