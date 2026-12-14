module programs.map_nested_collections

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

record Warehouse { name: Text, bins: Map<Text, List<Int64>> }

enum Snapshot {
    blank,
    taken(at: Int64, data: Map<Text, Int64>),
}

function show(m: Map<Text, Int64>) -> Text effects { pure } {
    var out = "["
    for (key, value) in m {
        if length(out) > 1 { out += ", " }
        out += key + ": " + to_text(value)
    }
    return out + "]"
}

function show_list(xs: List<Int64>) -> Text effects { pure } {
    var out = "["
    for i in 0 .. length(xs) {
        if i > 0 { out += ", " }
        out += to_text(xs[i])
    }
    return out + "]"
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    // A map of lists.
    var bins: Map<Text, List<Int64>> = ["a": [1], "b": []]
    bins["a"] += [2, 3]
    bins["b"] += [9]
    bins["c"] = bins["a"] + bins["b"]
    bins["a"][0] = 100
    for (name, values) in bins {
        console.write(name + "=" + show_list(values) + " ")
    }
    console.write("\n")
    // A list of maps.
    var rows = [["x": 1], ["x": 2, "y": 3]]
    rows[0]["y"] = 10
    rows += [[:]]
    rows[2]["z"] = 0
    for row in rows { console.write(show(row)) }
    console.write("\n")
    // A map of maps.
    var table: Map<Text, Map<Text, Int64>> = [:]
    table["r1"] = ["c1": 1]
    table["r1"]["c2"] = 2
    table["r2"] = table["r1"]
    table["r2"]["c1"] += 40
    table["r1"] = remove(table["r1"], "c1")
    for (row, cells) in table { console.write(row + show(cells)) }
    console.write(" " + to_text(table["r2"]["c1"]) + "\n")
    // A map in a record.
    var house = Warehouse { name = "north", bins = bins }
    house.bins["d"] = [4]
    house.bins["a"][1] += 1
    console.write(house.name + " " + to_text(length(house.bins)) + " " + show_list(house.bins["a"]) + " " + to_text(length(bins)) + "\n")
    // A map in an enum payload.
    let snap = Snapshot.taken(3, rows[1])
    match snap {
        taken(at, data) => console.write(to_text(at) + show(data) + "\n")
        blank => console.write("blank\n")
    }
    // Lists of maps of lists.
    var deep: List<Map<Int64, List<Text>>> = [[1: ["a"]], [2: ["b", "c"]]]
    deep[1][2][0] = "B"
    deep[0][1] += ["z"]
    deep[0][7] = []
    var words = ""
    for level in deep {
        for (number, texts) in level {
            words += to_text(number) + ":"
            for text in texts { words += text }
            words += " "
        }
    }
    console.write(words + "\n")
}
