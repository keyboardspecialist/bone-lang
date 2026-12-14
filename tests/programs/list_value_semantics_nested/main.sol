module programs.list_value_semantics_nested

// Lists of lists and records holding lists: an element taken out, put back,
// or shared between two positions is a separate value each time.

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

record Board { cells: List<List<Int64>>, name: Text }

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

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    // Two elements from the same variable.
    let a = [1, 2]
    var g = [a, a]
    g[0][0] = 9
    g[1] += [3]
    console.write("shared " + show2(g) + " a " + show(a) + "\n")
    // One element assigned from another, then the source changed.
    g[1] = g[0]
    g[0][1] = 7
    console.write("assigned " + show2(g) + "\n")
    // A swap through a temporary.
    let t = g[0]
    g[0] = g[1]
    g[1] = t
    g[0][0] = -5
    console.write("swapped " + show2(g) + " temporary " + show(t) + "\n")
    // A row taken out, then the grid changed in place and by appending.
    var grid = [[1, 2], [3, 4]]
    let row0 = grid[0]
    let snapshot = grid
    grid[0][0] = 100
    grid[1] += [5]
    var other = grid
    other[1][0] = 300
    grid[0] = grid[0] + [6]
    console.write("grid " + show2(grid) + " row0 " + show(row0) + " snapshot " + show2(snapshot) + " other " + show2(other) + "\n")
    // Appending elements of the list to itself.
    var h = [[1], [2]]
    h[0] += h[1]
    h[1] += h[0]
    h += h
    h[3][0] = 77
    console.write("self " + show2(h) + "\n")
    // A record holding a grid.
    var board = Board { cells = [[0, 0], [0, 0]], name = "b" }
    let saved = board
    board.cells[1][1] = 9
    let cells = board.cells
    board.cells[0][0] = 8
    board.cells += [[7]]
    console.write("board " + show2(board.cells) + " saved " + show2(saved.cells) + " cells " + show2(cells) + "\n")
    // Records in a list copied from one record.
    let base = Board { cells = [[1]], name = "base" }
    var boards = [base, base]
    boards[0].cells[0][0] = 10
    boards[1].cells[0] += [20]
    boards[1].name = "second"
    console.write("boards " + show2(boards[0].cells) + " " + show2(boards[1].cells) + " " + boards[1].name + " base " + show2(base.cells) + " " + base.name + "\n")
    // Three levels deep.
    var cube = [[[1, 2], [3]], [[4]]]
    let layer = cube[0]
    let line = cube[0][0]
    cube[0][0][1] = 20
    cube[1] = layer
    cube[1][1][0] = 30
    console.write("cube " + show2(cube[0]) + " " + show2(cube[1]) + " layer " + show2(layer) + " line " + show(line) + "\n")
}
