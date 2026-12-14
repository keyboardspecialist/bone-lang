module programs.map_value_semantics_holders

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

enum Slot { empty, full(m: Map<Text, Int64>) }

function show(m: Map<Text, Int64>) -> Text effects { pure } {
    var out = "["
    for (k, v) in m {
        if length(out) > 1 { out += "," }
        out += k + ":" + to_text(v)
    }
    return out + "]"
}

function mutate_all(ms: inout List<Map<Text, Int64>>) -> () effects { pure } {
    for i in 0 .. length(ms) { ms[i]["n"] = i }
}

function keep_and_return(m: Map<Text, Int64>) -> (Map<Text, Int64>, Map<Text, Int64>) effects { pure } {
    var x = m
    let y = x
    x["k"] = 1
    return (x, y)
}

function twice<K, V>(m: Map<K, V>, k: K, v: V) -> Map<K, V> effects { pure } {
    var out = m
    out[k] = v
    return out
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    var m = ["a": 1]
    var list = [m, m]
    list[0]["b"] = 2
    m["c"] = 3
    let list2 = list
    mutate_all(list)
    console.write(show(m) + show(list[0]) + show(list[1]) + show(list2[0]) + show(list2[1]) + "\n")
    let slot = Slot.full(m)
    m["a"] = 100
    match slot {
        full(held) => console.write(show(held) + "\n")
        empty => console.write("empty\n")
    }
    var maybe = get(["x": m], "x")
    m["a"] = 200
    match maybe {
        some(v) => console.write(show(v) + show(m) + "\n")
        none => console.write("none\n")
    }
    let ks = keys(m)
    m = remove(m, "a")
    m["a"] = 0
    console.write(ks[0] + ks[1] + " " + show(m) + "\n")
    let pair = keep_and_return(m)
    console.write(show(pair.0) + show(pair.1) + "\n")
    var key = ["k": 1]
    var by_map: Map<Map<Text, Int64>, Text> = [key: "first"]
    key["k"] = 2
    by_map[key] = "second"
    key["k"] = 1
    console.write(by_map[key] + " " + to_text(length(by_map)) + "\n")
    let t1 = twice(m, "q", 9)
    let t2 = twice(t1, "q", 10)
    console.write(show(t1) + show(t2) + show(m) + "\n")
    var history: List<Map<Text, Int64>> = []
    var cur: Map<Text, Int64> = [:]
    var i = 0
    while i < 3 decreases { 3 - i } {
        cur["s" + to_text(i)] = i
        history += [cur]
        i += 1
    }
    cur["s0"] = 99
    console.write(show(history[0]) + show(history[1]) + show(history[2]) + show(cur) + "\n")
    var nest = ["o": ["i": 1]]
    var inner = nest["o"]
    inner["i"] = 5
    nest["o"]["j"] = 6
    console.write(show(inner) + show(nest["o"]) + "\n")
    var swap_a = ["a": 1]
    var swap_b = ["b": 2]
    let tmp = swap_a
    swap_a = swap_b
    swap_b = tmp
    swap_a["x"] = 1
    swap_b["y"] = 2
    console.write(show(swap_a) + show(swap_b) + show(tmp) + "\n")
}
