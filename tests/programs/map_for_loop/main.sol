module programs.map_for_loop

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

function show(m: Map<Text, Int64>) -> Text effects { pure } {
    var out = "["
    for (k, v) in m {
        if length(out) > 1 { out += "," }
        out += k + ":" + to_text(v)
    }
    return out + "]"
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    // The loop goes through the map as it was when the loop started.
    var m = ["a": 1, "b": 2, "c": 3]
    for (k, v) in m {
        m = remove(m, "c")
        m["new" + k] = v
        console.write(k + "=" + to_text(v) + " ")
    }
    console.write(show(m) + "\n")
    // Removing every entry while looping.
    for (k, _) in m {
        m = remove(m, k)
    }
    console.write(show(m) + " " + to_text(length(m)) + "\n")
    // break and continue.
    let scores = ["ann": 3, "bob": 0, "cy": 7, "dee": 9]
    var visited = ""
    for (name, score) in scores {
        if score == 0 { continue }
        if score > 8 { break }
        visited += name + " "
    }
    console.write(visited + "\n")
    // Names may be '_'.
    var n = 0
    for (_, _) in scores { n += 1 }
    for (_, score) in scores { n += score }
    console.write(to_text(n) + "\n")
    // The loop source can be an expression: a call, a literal, a remove.
    for (k, v) in remove(scores, "ann") { console.write(k) }
    console.write("\n")
    for (k, v) in [3: "three", 1: "one"] { console.write(to_text(k) + v) }
    console.write("\n")
    // Nested loops over the same map.
    var pairs = 0
    for (a, x) in scores {
        for (b, y) in scores {
            if a < b && x + y > 5 { pairs += 1 }
        }
    }
    console.write(to_text(pairs) + "\n")
}
