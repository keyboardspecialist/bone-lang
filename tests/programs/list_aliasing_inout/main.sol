module programs.list_aliasing_inout

// A caller keeps copies of a list (in variables, records and other lists)
// and then passes the list as inout: only the passed variable changes.

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

record Snapshot { rows: List<List<Int64>>, label: Text }

function show(xs: List<Int64>) -> Text effects { pure } {
    var out = "["
    for i in 0 .. length(xs) {
        if i > 0 { out += "," }
        out += to_text(xs[i])
    }
    return out + "]"
}

function show2(xss: List<List<Int64>>) -> Text effects { pure } {
    var out = ""
    for xs in xss { out += show(xs) }
    return out
}

function scale(grid: inout List<List<Int64>>, factor: Int64) -> () effects { pure } {
    for r in 0 .. length(grid) {
        for c in 0 .. length(grid[r]) { grid[r][c] *= factor }
    }
    grid[0] += [factor]
}

// Changes the list it was given and returns what it saw first.
function rotate(xs: inout List<Int64>) -> List<Int64> effects { pure } {
    let seen = xs
    if length(xs) > 0 {
        var out: List<Int64> = []
        for i in 1 .. length(xs) { out += [xs[i]] }
        xs = out + [seen[0]]
    }
    return seen
}

// Calls itself with the same inout list; each level keeps its own copy.
function nest(xs: inout List<Int64>, depth: Int64) -> Text effects { pure } decreases { depth } {
    if depth == 0 { return "" }
    let mine = xs
    xs[0] += 1
    xs += [depth]
    let deeper = nest(xs, depth - 1)
    return show(mine) + deeper
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    var grid = [[1, 2], [3]]
    let row = grid[0]
    let copy = grid
    let snapshot = Snapshot { rows = grid, label = "before" }
    let wrapped = [grid, grid]
    scale(grid, 10)
    console.write("grid " + show2(grid) + " row " + show(row) + " copy " + show2(copy) + "\n")
    console.write("snapshot " + show2(snapshot.rows) + " wrapped " + show2(wrapped[0]) + show2(wrapped[1]) + "\n")
    var holder = Snapshot { rows = [[5, 6, 7]], label = "h" }
    let kept = holder
    scale(holder.rows, 2)
    console.write("field " + show2(holder.rows) + " kept " + show2(kept.rows) + "\n")
    var xs = [1, 2, 3]
    let first = rotate(xs)
    let second = rotate(xs)
    console.write("rotate " + show(first) + show(second) + show(xs) + "\n")
    var ys = [0]
    let trail = nest(ys, 3)
    console.write("nest " + trail + " " + show(ys) + "\n")
}
