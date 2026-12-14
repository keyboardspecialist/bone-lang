module programs.map_value_semantics_calls

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

record Box { m: Map<Text, Int64>, n: Int64 }

function show(m: Map<Text, Int64>) -> Text effects { pure } {
    var out = "["
    for (k, v) in m {
        if length(out) > 1 { out += "," }
        out += k + ":" + to_text(v)
    }
    return out + "]"
}

function id(m: Map<Text, Int64>) -> Map<Text, Int64> effects { pure } { return m }

function set_in(m: inout Map<Text, Int64>, k: Text, v: Int64) -> () effects { pure } { m[k] = v }

function changed_copy(m: Map<Text, Int64>) -> Map<Text, Int64> effects { pure } {
    var mine = m
    mine["z"] = 26
    mine["a"] += 100
    return mine
}

function param_mutated(m: Map<Text, Int64>, other: Map<Text, Int64>) -> Text effects { pure } {
    var local = m
    local["a"] = 0 - 1
    return show(local) + show(other) + show(m)
}

function grow(m: inout Map<Text, Int64>, snapshot: Map<Text, Int64>) -> Text effects { pure } {
    m["new"] = 1
    m = remove(m, "a")
    return show(snapshot)
}

function bump_old(m: inout Map<Text, Int64>) -> () effects { pure }
ensures {
    length(m) == length(old(m)) + 1
    all (k, v) in old(m) { m[k] == v + 1 }
    old(m) != m
}
{
    for (k, _) in m {
        m[k] += 1
    }
    m["fresh"] = 0
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    var a = ["a": 1, "b": 2]
    let b = a
    a["a"] = 10
    a["c"] = 3
    let c = id(a)
    a = remove(a, "b")
    var d = c
    d["d"] = 4
    console.write(show(a) + show(b) + show(c) + show(d) + "\n")
    set_in(a, "a", 7)
    let e = changed_copy(a)
    console.write(show(a) + show(e) + "\n")
    console.write(param_mutated(a, a) + show(a) + "\n")
    let before = a
    console.write(grow(a, before) + show(a) + show(before) + "\n")
    bump_old(a)
    console.write(show(a) + show(before) + "\n")
    var box = Box { m = a, n = 1 }
    let held = box
    box.m["c"] = 300
    a["c"] = 0
    console.write(show(box.m) + show(held.m) + show(a) + "\n")
    var loop_map = ["x": 1, "y": 2]
    for (k, v) in loop_map {
        loop_map[k] = v * 10
        loop_map["w" + k] = v
        console.write(k + "=" + to_text(v) + " ")
    }
    console.write(show(loop_map) + "\n")
    var self_ref = ["s": 1]
    self_ref["t"] = length(self_ref)
    self_ref["u"] = { self_ref["s"] = 50
        self_ref["s"] }
    console.write(show(self_ref) + "\n")
    var mm: Map<Text, Map<Text, Int64>> = ["one": ["a": 1]]
    let inner = mm["one"]
    mm["one"]["a"] = 2
    mm["two"] = mm["one"]
    mm["two"]["b"] = 3
    let snap = mm
    mm["one"] = remove(mm["one"], "a")
    console.write(show(inner) + show(mm["one"]) + show(mm["two"]) + show(snap["one"]) + "\n")
}
