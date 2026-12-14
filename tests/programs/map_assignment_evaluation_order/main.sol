module programs.map_assignment_evaluation_order

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

capability Configuration {
    function read(key: Text) -> Option<Text> effects { configuration.read<Self> }
}

function show(m: Map<Text, Int64>) -> Text effects { pure } {
    var out = "["
    for (key, value) in m {
        if length(out) > 1 { out += ", " }
        out += key + ": " + to_text(value)
    }
    return out + "]"
}

@entry
public function launch(console: capability Console, configuration: capability Configuration) -> ()
effects { console.write<console>, configuration.read<configuration> }
{
    let mode = match configuration.read("mode") {
        some(text) => text
        none => ""
    }
    // m[k] = e: the key is evaluated, then e, then the entry is written.
    var m = ["a": 1]
    m["b"] = { m["a"] = 50
        m["a"] + 1 }
    console.write(show(m) + "\n")
    // m[k] op= e reads m[k] before e runs: e's change to m[k] is overwritten.
    var n = ["a": 1, "b": 2]
    n["b"] += { n["b"] = 100
        n["c"] = 7
        5 }
    console.write(show(n) + "\n")
    // A key computed by a block runs before the value.
    var o: Map<Text, Int64> = [:]
    o[{ o["first"] = 1
        "second" }] = length(o)
    console.write(show(o) + "\n")
    if mode == "removed" {
        // The entry is checked again before the write: removing it in e is a defect.
        var p = ["a": 1, "b": 2]
        p["a"] += { p = remove(p, "a")
            10 }
        console.write(show(p) + "\n")
    }
    if mode == "replaced" {
        // Replacing the whole map in e keeps the key present: the old value is used.
        var q = ["a": 1]
        q["a"] += { q = ["a": 1000, "z": 0]
            10 }
        console.write(show(q) + "\n")
    }
}
