module programs.map_insertion_order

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

function show_keys(names: List<Text>) -> Text effects { pure } {
    var out = ""
    for name in names { out += name + " " }
    return out
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    var m: Map<Text, Int64> = [:]
    m["c"] = 1
    m["a"] = 2
    m["b"] = 3
    console.write("inserted:    " + show(m) + " keys " + show_keys(keys(m)) + "\n")
    // Replacing keeps the position.
    m["c"] = 10
    m["a"] += 5
    console.write("replaced:    " + show(m) + " keys " + show_keys(keys(m)) + "\n")
    // Removing keeps the order of the rest.
    m = remove(m, "a")
    console.write("removed a:   " + show(m) + " keys " + show_keys(keys(m)) + "\n")
    // A removed key comes back at the end.
    m["a"] = 7
    console.write("re-inserted: " + show(m) + " keys " + show_keys(keys(m)) + "\n")
    m = remove(m, "c")
    m = remove(m, "b")
    m["c"] = 1
    m["b"] = 0
    console.write("shuffled:    " + show(m) + " keys " + show_keys(keys(m)) + "\n")
    // Integer keys keep insertion order too, not numeric order.
    var numbers: Map<Int64, Text> = [:]
    for i in 0 .. 6 {
        numbers[(i * 4) % 7] = to_text(i)
    }
    var line = ""
    for (key, value) in numbers {
        line += to_text(key) + "=" + value + " "
    }
    console.write(line + "\n")
    for (_, value) in numbers {
        console.write(value)
    }
    console.write("\n")
    for (key, _) in numbers {
        console.write(to_text(key))
    }
    console.write("\n")
}
