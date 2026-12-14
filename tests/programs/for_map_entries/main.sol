module programs.for_map_entries

// for (key, value) in map visits entries in insertion order; either name may
// be _; the map is a snapshot taken when the loop begins.

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    var stock = ["pear": 3, "fig": 0, "plum": 7]
    stock["apple"] = 1
    stock["pear"] = 30
    for (name, count) in stock { console.write(name + "=" + to_text(count) + " ") }
    console.write("\n")
    for (name, _) in stock { console.write(name + " ") }
    var total = 0
    for (_, count) in stock { total += count }
    console.write("total " + to_text(total) + "\n")
    // Changing the map in the body affects neither the entries visited nor
    // their values.
    for (name, count) in stock {
        stock[name + "!"] = count
        stock["fig"] = 100
        stock = remove(stock, "plum")
        console.write(name + ":" + to_text(count) + " ")
    }
    console.write("\n")
    for (name, count) in stock { console.write(name + "=" + to_text(count) + " ") }
    console.write("\n")
    // Keys that are lists, and lists as values.
    let groups = [[1, 2]: ["a", "b"], []: [], [3]: ["c"]]
    for (key, values) in groups {
        console.write(to_text(length(key)) + "/" + to_text(length(values)) + " ")
        for value in values { console.write(value) }
        console.write(" ")
    }
    console.write("\n")
    let empty: Map<Text, Int64> = [:]
    for (k, v) in empty { console.write("never\n") }
}
