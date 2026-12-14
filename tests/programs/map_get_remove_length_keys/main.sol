module programs.map_get_remove_length_keys

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

function show(m: Map<Text, Int64>) -> Text effects { pure } {
    var out = "["
    for (key, value) in m {
        if length(out) > 1 { out += ", " }
        out += key + ": " + to_text(value)
    }
    return out + "]"
}

function describe(value: Option<Int64>) -> Text effects { pure } {
    return match value {
        some(v) => "some " + to_text(v)
        none => "none"
    }
}

function joined(names: List<Text>) -> Text effects { pure } {
    var out = ""
    for name in names { out += name + "," }
    return out
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    var m = ["a": 1, "b": 0, "c": 3]
    console.write(describe(get(m, "a")) + " " + describe(get(m, "b")) + " " + describe(get(m, "z")) + "\n")
    console.write(to_text(length(m)) + " " + joined(keys(m)) + "\n")
    // Removing an absent key gives the same map.
    let same = remove(m, "z")
    if same == m { console.write("absent: unchanged " + show(same) + "\n") }
    // Removing is not in place: the original stays.
    let without_b = remove(m, "b")
    console.write(show(without_b) + " " + show(m) + "\n")
    m = remove(m, "a")
    m = remove(m, "c")
    console.write(show(m) + " " + to_text(length(m)) + " " + joined(keys(m)) + "\n")
    m = remove(m, "b")
    console.write("emptied: " + show(m) + " " + to_text(length(m)) + " '" + joined(keys(m)) + "' " + describe(get(m, "b")) + "\n")
    m = remove(m, "b")
    m["b"] = 5
    m["a"] = 6
    console.write("refilled: " + show(m) + " " + joined(keys(m)) + "\n")
    // keys is a new list: changing the map later does not change it.
    var names = keys(m)
    m["q"] = 1
    names += ["extra"]
    console.write(joined(names) + " " + to_text(length(m)) + "\n")
    // get on nested maps and maps with other value types.
    let nested = ["outer": ["inner": 42]]
    match get(nested, "outer") {
        some(inner) => console.write("inner " + describe(get(inner, "inner")) + " " + describe(get(inner, "other")) + "\n")
        none => console.write("no outer\n")
    }
    let empty: Map<Int64, Text> = [:]
    let looked = get(empty, 0)
    if looked == Option.none { console.write("empty map: none, length " + to_text(length(empty)) + ", keys " + to_text(length(keys(empty))) + "\n") }
    let removed_from_empty = remove(empty, 1)
    console.write(to_text(length(removed_from_empty)) + "\n")
}
