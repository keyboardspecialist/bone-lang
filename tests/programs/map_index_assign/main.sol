module programs.map_index_assign

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

capability Configuration {
    function read(key: Text) -> Option<Text> effects { configuration.read<Self> }
}

record Item { count: Int64, tags: List<Text> }

function setting(configuration: borrow capability Configuration, key: Text) -> Text
effects { configuration.read<configuration> }
{
    return match configuration.read(key) {
        some(text) => text
        none => ""
    }
}

function show(m: Map<Text, Int64>) -> Text effects { pure } {
    var out = "["
    for (key, value) in m {
        if length(out) > 1 { out += ", " }
        out += key + ": " + to_text(value)
    }
    return out + "]"
}

function show_item(item: Item) -> Text effects { pure } {
    var out = to_text(item.count) + "("
    for tag in item.tags { out += tag + " " }
    return out + ")"
}

@entry
public function launch(console: capability Console, configuration: capability Configuration) -> ()
effects { console.write<console>, configuration.read<configuration> }
{
    let key = setting(configuration, "key")
    var counts = ["a": 1, "b": 2]
    counts["c"] = 3
    counts["a"] = 10
    counts["b"] += 5
    counts["c"] *= 4
    console.write(show(counts) + "\n")
    var items = ["a": Item { count = 1, tags = ["x"] }]
    items["a"].count += 1
    items["a"].tags[0] = "y"
    items["a"].tags += ["z"]
    items["b"] = Item { count = 0, tags = [] }
    items["b"].count = 7
    console.write(show_item(items["a"]) + " " + show_item(items["b"]) + "\n")
    var lists = ["a": [1, 2, 3]]
    lists["a"][1] = 20
    lists["a"][2] += 10
    console.write(to_text(lists["a"][0]) + " " + to_text(lists["a"][1]) + " " + to_text(lists["a"][2]) + "\n")
    let mode = setting(configuration, "mode")
    if mode == "add" {
        counts[key] += 1
        console.write("added: " + show(counts) + "\n")
    }
    if mode == "field" {
        items[key].count = 1
        console.write("field: " + show_item(items[key]) + "\n")
    }
    if mode == "element" {
        lists[key][0] = 0
        console.write("element: " + to_text(lists[key][0]) + "\n")
    }
    if mode == "index" {
        lists["a"][length(key)] = 0
        console.write("index: " + to_text(lists["a"][length(key)]) + "\n")
    }
    if mode == "insert" {
        counts[key] = 0
        console.write("inserted: " + show(counts) + "\n")
    }
}
