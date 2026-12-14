module programs.map_literal_evaluation_order

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

function key_of(console: borrow capability Console, k: Text) -> Text effects { console.write<console> } {
    console.write("key " + k + "\n")
    return k
}

function val_of(console: borrow capability Console, v: Int64) -> Int64 effects { console.write<console> } {
    console.write("val " + to_text(v) + "\n")
    return v
}

// Keys and values are evaluated left to right, each key before its value,
// even when a later key repeats an earlier one.
@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    var m = [key_of(console, "a"): val_of(console, 1), key_of(console, "b"): val_of(console, 2), key_of(console, "a"): val_of(console, 3)]
    m[key_of(console, "c")] = val_of(console, 4)
    m[key_of(console, "a")] += val_of(console, 10)
    console.write(to_text(m[key_of(console, "a")]) + "\n")
    var deep = [[[[[["x": [[[1]]]]]]]]]
    deep[0][0][0][0][0]["x"][0][0][0] += 41
    console.write(to_text(deep[0][0][0][0][0]["x"][0][0][0]) + "\n")
    var mk: Map<Map<Map<Text, Int64>, Int64>, Int64> = [[["a": 1]: 2]: 3]
    mk[[["a": 1]: 2]] += 1
    mk[[[:]: 0]] = 9
    console.write(to_text(mk[[["a": 1]: 2]]) + to_text(length(mk)) + "\n")
    let calls = [key_of(console, "z"): [key_of(console, "y"): 1]]
    console.write(to_text(calls["z"]["y"]) + "\n")
    let get_sum = sum (k, v) in [1: 2, 3: 4] { k * v }
    console.write(to_text(get_sum) + "\n")
}
