module programs.for_list_basic

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

record Item { name: Text, price: Int64 }

function squares(n: Int64) -> List<Int64> effects { pure } {
    var out: List<Int64> = []
    for i in 0 .. n { out += [i * i] }
    return out
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    // One line per element, in order.
    let items = [Item { name = "pear", price = 3 }, Item { name = "fig", price = 5 }, Item { name = "plum", price = 2 }]
    var total = 0
    for item in items {
        console.write(item.name + " costs " + to_text(item.price) + "\n")
        total += item.price
    }
    console.write("total " + to_text(total) + "\n")
    // Over a literal, a function result and a concatenation.
    for word in ["one", "two"] { console.write(word + " ") }
    for square in squares(4) { console.write(to_text(square) + " ") }
    for x in [7] + squares(2) + [8] { console.write(to_text(x) + " ") }
    console.write("\n")
    // Over an empty list: the body never runs.
    let empty: List<Item> = []
    for item in empty { console.write("never\n") }
    for x in squares(0) { console.write("never\n") }
    // Over a list of lists and an element of one.
    let grid = [[1, 2], [], [3]]
    for row in grid {
        console.write("row of " + to_text(length(row)) + ":")
        for x in row { console.write(" " + to_text(x)) }
        console.write("\n")
    }
    for x in grid[0] { console.write(to_text(x * 100) + " ") }
    console.write("\n")
    // Over a field and over a block.
    for x in {
        let base = squares(3)
        base + base
    } { console.write(to_text(x)) }
    console.write("\n")
}
