module programs.for_source_changed_in_body

// The list a for loop goes through is the value it had when the loop began:
// appending to, assigning into or replacing the variable it came from in the
// body changes neither the elements visited nor their number.

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

record Queue { items: List<Int64>, name: Text }

function show(xs: List<Int64>) -> Text effects { pure } {
    var out = "["
    for i in 0 .. length(xs) {
        if i > 0 { out += "," }
        out += to_text(xs[i])
    }
    return out + "]"
}

function clear(xs: inout List<Int64>) -> () effects { pure } { xs = [] }

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    var xs = [1, 2, 3]
    for x in xs {
        xs += [x * 10]
        console.write(to_text(x) + " ")
    }
    console.write("appended " + show(xs) + "\n")
    var ys = [1, 2, 3]
    for y in ys {
        ys[2] = 300
        ys[0] = y * 100
        console.write(to_text(y) + " ")
    }
    console.write("assigned " + show(ys) + "\n")
    var zs = [1, 2, 3]
    for z in zs {
        zs = [9]
        console.write(to_text(z) + " ")
    }
    console.write("replaced " + show(zs) + "\n")
    var ws = [4, 5]
    for w in ws {
        clear(ws)
        console.write(to_text(w) + " ")
    }
    console.write("cleared through inout " + show(ws) + "\n")
    var queue = Queue { items = [1, 2], name = "q" }
    for item in queue.items {
        queue.items += [item + 2]
        queue = Queue { items = queue.items, name = queue.name + "!" }
        console.write(to_text(item) + " ")
    }
    console.write("field " + show(queue.items) + " " + queue.name + "\n")
    var grid = [[1, 2], [3]]
    for row in grid {
        grid[1] += [0]
        grid += [row]
        for x in row {
            grid[0] = []
            console.write(to_text(x) + " ")
        }
    }
    console.write("grid " + to_text(length(grid)) + " " + show(grid[1]) + "\n")
    // A range over the length of a list that grows in the body.
    var growing = [1]
    for i in 0 .. length(growing) + 1 {
        growing += [i]
    }
    console.write("range " + show(growing) + "\n")
}
