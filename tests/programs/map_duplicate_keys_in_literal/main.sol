module programs.map_duplicate_keys_in_literal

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

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    // A key written twice keeps its first position and its last value.
    let twice = ["a": 1, "b": 2, "a": 3]
    console.write(show(twice) + " " + to_text(length(twice)) + "\n")
    let thrice = ["k": 1, "k": 2, "k": 3]
    console.write(show(thrice) + " " + to_text(length(thrice)) + "\n")
    let interleaved = ["x": 1, "y": 2, "z": 3, "y": 20, "x": 10]
    console.write(show(interleaved) + "\n")
    // Keys that are equal values written differently are the same key.
    let computed = [to_text(1): 1, "1": 2, "" + "1": 3]
    console.write(show(computed) + "\n")
    let ints = [1 + 1: "two", 2: "zwei", 4 / 2: "deux"]
    console.write(to_text(length(ints)) + " " + ints[2] + "\n")
    if twice == ["a": 3, "b": 2] { console.write("equal to the deduplicated map\n") }
}
