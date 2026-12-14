module programs.map_value_semantics_recursion_and_loops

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

function both(a: Map<Text, Int64>, b: Map<Text, Int64>) -> Text effects { pure } {
    var x = a
    var y = b
    x["x"] = 1
    y["y"] = 2
    return show(x) + show(y) + show(a) + show(b)
}

function levels(m: Map<Text, Int64>, depth: Int64) -> Text effects { pure } decreases { depth } {
    if depth == 0 { return show(m) }
    var mine = m
    mine["d" + to_text(depth)] = depth
    let deeper = levels(mine, depth - 1)
    mine["after"] = depth
    return deeper + show(mine) + show(m)
}

function inner_change(m: inout Map<Text, Int64>) -> () effects { pure } {
    m["inner"] = 1
}

function outer_change(m: inout Map<Text, Int64>) -> Text effects { pure } {
    let before = m
    inner_change(m)
    let middle = m
    m["outer"] = 2
    inner_change(m)
    return show(before) + show(middle)
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    var m = ["a": 1]
    console.write(both(m, m) + show(m) + "\n")
    console.write(levels(m, 3) + "\n")
    console.write(outer_change(m) + show(m) + "\n")
    var rows = [["x": 0], ["x": 1]]
    for row in rows {
        rows[0]["x"] += 10
        rows[1] = remove(rows[1], "x")
        console.write(show(row) + " ")
    }
    console.write(show(rows[0]) + show(rows[1]) + "\n")
    var mm = ["p": ["v": 1], "q": ["v": 2]]
    for (k, inner) in mm {
        mm[k]["v"] += 100
        mm["p"]["w"] = 5
        console.write(k + show(inner) + show(mm[k]) + " ")
    }
    console.write("\n")
    match get(mm, "q") {
        some(inner) => {
            mm["q"]["z"] = 1
            console.write(show(inner) + show(mm["q"]) + "\n")
        }
        none => console.write("none\n")
    }
    var n = ["n": 1]
    let pick = if length(n) > 0 { n } else { m }
    n["n"] = 2
    let t = (n, m)
    n["n"] = 3
    m = m
    m["self"] = m["a"]
    var b = n
    n = b
    n["n"] = 4
    console.write(show(pick) + show(t.0) + show(t.1) + show(m) + show(b) + show(n) + "\n")
    var frozen_all: List<Map<Text, Int64>> = []
    var acc: Map<Text, Int64> = [:]
    for i in 0 .. 3 {
        let frozen = acc
        acc["k" + to_text(i)] = i
        acc = remove(acc, "k0")
        frozen_all += [frozen]
    }
    console.write(show(frozen_all[0]) + show(frozen_all[1]) + show(frozen_all[2]) + show(acc) + "\n")
}
