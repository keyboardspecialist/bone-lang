module programs.map_value_semantics_inout_and_old

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

record Inv { items: Map<Text, Int64>, log: List<Map<Text, Int64>> }

function show(m: Map<Text, Int64>) -> Text effects { pure } {
    var out = "["
    for (k, v) in m {
        if length(out) > 1 { out += "," }
        out += k + ":" + to_text(v)
    }
    return out + "]"
}

function drop_zeros(m: inout Map<Text, Int64>) -> () effects { pure }
ensures {
    all (k, v) in m { v != 0 }
    all (k, v) in old(m) { v == 0 || m[k] == v }
    count (k, v) in old(m) { v == 0 } == length(old(m)) - length(m)
}
{
    for (k, v) in m {
        if v == 0 { m = remove(m, k) }
    }
}

function snapshot_then_change(inv: inout Inv) -> () effects { pure } {
    inv.log += [inv.items]
    inv.items["new"] = 1
    inv.log += [inv.items]
    inv.items = remove(inv.items, "new")
    inv.log[0]["logged"] = 1
}

function rebuild(m: Map<Text, Int64>) -> Map<Text, Int64> effects { pure } {
    var out = m
    for (k, v) in m {
        out = remove(out, k)
        out[k] = v + 1
    }
    return out
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    var m = ["a": 0, "b": 1, "c": 0, "d": 2]
    let original = m
    drop_zeros(m)
    console.write(show(m) + show(original) + "\n")
    var inv = Inv { items = original, log = [] }
    snapshot_then_change(inv)
    console.write(show(inv.items) + show(inv.log[0]) + show(inv.log[1]) + show(original) + "\n")
    let r = rebuild(original)
    console.write(show(r) + show(original) + "\n")
    var copy = original
    copy = remove(copy, "a")
    copy = remove(copy, "zz")
    copy["a"] = 5
    console.write(show(copy) + show(original) + to_text(length(remove(original, "b"))) + "\n")
    if copy == ["b": 1, "c": 0, "d": 2, "a": 5] { console.write("eq\n") }
    var all_gone = ["only": 1]
    all_gone = remove(all_gone, "only")
    console.write(show(all_gone) + to_text(length(all_gone)) + "\n")
    all_gone["only"] = 2
    console.write(show(all_gone) + "\n")
}
