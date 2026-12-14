module programs.list_aliasing_loops

// Snapshots taken inside loops keep their values while the loop goes on
// changing the list they were taken from.

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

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
    // A history of the same list.
    var current = [0, 0]
    var history: List<List<Int64>> = []
    for i in 1 .. 4 {
        current[0] = i
        history += [current]
        current[1] += 10
    }
    console.write("history " + show2(history) + " current " + show(current) + "\n")
    // A copy taken at the start of each iteration.
    var ys = [1, 2, 3]
    var total = 0
    for i in 0 .. 3 {
        let copy = ys
        ys[i] = 0
        total = total * 10 + copy[i] + length(copy)
    }
    console.write("copies " + to_text(total) + " ys " + show(ys) + "\n")
    // The loop variable holds an element while the list changes.
    var rows = [[1], [2]]
    for row in rows {
        rows[0][0] += 100
        rows[1] = [0]
        console.write("row " + show(row) + " rows " + show2(rows) + "\n")
    }
    // A while loop keeping the previous value.
    var previous = [0]
    var now = [0]
    var n = 0
    while n < 3 decreases { 3 - n } {
        previous = now
        now[0] += 1
        n += 1
    }
    console.write("previous " + show(previous) + " now " + show(now) + "\n")
    // A frozen copy in the middle of a loop that keeps appending.
    var h: List<Int64> = []
    for i in 0 .. 6 {
        h += [i]
        if i == 3 {
            let frozen = h
            h[0] = 100
            console.write("frozen " + show(frozen) + " h " + show(h) + "\n")
        }
    }
    console.write("h " + show(h) + "\n")
    // The iterated list itself is a snapshot.
    var source = [1, 2, 3]
    for x in source {
        source[0] += x
        source += [x * 10]
    }
    console.write("source " + show(source) + "\n")
}
