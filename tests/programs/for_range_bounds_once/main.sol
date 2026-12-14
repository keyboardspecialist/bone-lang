module programs.for_range_bounds_once

// The bounds of a range and the list of a for loop are evaluated exactly
// once, low bound first, before the first iteration.

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

function note(console: borrow capability Console, label: Text, value: Int64) -> Int64
effects { console.write<console> }
{
    console.write(label + " ")
    return value
}

function listed(console: borrow capability Console, xs: List<Int64>) -> List<Int64>
effects { console.write<console> }
{
    console.write("list ")
    return xs
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    for i in note(console, "low", 1) .. note(console, "high", 4) {
        console.write(to_text(i) + " ")
    }
    console.write("\n")
    // Bounds that are full expressions: .. binds loosest.
    let xs = [5, 6, 7]
    for i in note(console, "low", 0) + 1 .. length(xs) - 1 + note(console, "high", 1) {
        console.write(to_text(xs[i]) + " ")
    }
    console.write("\n")
    // An empty or reversed range still evaluates both bounds.
    for i in note(console, "low", 3) .. note(console, "high", 3) { console.write("never ") }
    for i in note(console, "low", 9) .. note(console, "high", 2) { console.write("never ") }
    console.write("\n")
    for x in listed(console, [1, 2, 3]) { console.write(to_text(x) + " ") }
    console.write("\n")
    // Changing the variables the bounds came from does not change the loop.
    var low = 0
    var high = 3
    for i in low .. high {
        low += 10
        high += 10
        console.write(to_text(i) + ":" + to_text(low) + ":" + to_text(high) + " ")
    }
    console.write("\n")
    // The bounds of an inner loop are evaluated again for every outer iteration.
    for i in 0 .. 3 {
        for j in note(console, "from", i) .. note(console, "to", 3) {
            console.write(to_text(i) + to_text(j) + " ")
        }
    }
    console.write("\n")
}
