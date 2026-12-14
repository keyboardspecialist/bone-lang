module programs.map_value_semantics_wrappers_and_function_values

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

type Stock = refined Map<Text, Int64> where all (_, n) in self { n >= 0 }
type Ledger = distinct Map<Text, Int64>

record Pair { left: Map<Text, Int64>, right: Map<Text, Int64> }

function show(m: Map<Text, Int64>) -> Text effects { pure } {
    var out = "["
    for (k, v) in m {
        if length(out) > 1 { out += "," }
        out += k + ":" + to_text(v)
    }
    return out + "]"
}

function add_one(m: Map<Text, Int64>) -> Map<Text, Int64> effects { pure } {
    var out = m
    out["one"] = 1
    return out
}

function apply(f: function(Map<Text, Int64>) -> Map<Text, Int64> effects { pure }, m: Map<Text, Int64>) -> Map<Text, Int64> effects { pure } {
    let first = f(m)
    let second = f(first)
    return second
}

function swap_sides(p: inout Pair) -> () effects { pure } {
    let tmp = p.left
    p.left = p.right
    p.right = tmp
    p.left["moved"] = 1
}

function fill(m: inout Map<Text, Int64>, from: Map<Text, Int64>) -> () effects { pure } {
    for (k, v) in from { m[k] = v * 2 }
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    var raw = ["a": 1]
    let stock = Stock(raw)
    raw["a"] = 0 - 5
    var inner = stock.value
    inner["b"] = 2
    console.write(show(stock.value) + show(raw) + show(inner) + "\n")
    let ledger = Ledger(inner)
    inner = remove(inner, "a")
    console.write(show(ledger.value) + show(inner) + "\n")
    let f = add_one
    let base = ["z": 0]
    let applied = apply(f, base)
    console.write(show(applied) + show(base) + show(f(base)) + "\n")
    var p = Pair { left = base, right = applied }
    let before = p
    swap_sides(p)
    console.write(show(p.left) + show(p.right) + show(before.left) + show(before.right) + "\n")
    var target = ["t": 1]
    let source = target
    fill(target, source)
    console.write(show(target) + show(source) + "\n")
    var copies: Map<Text, Map<Text, Int64>> = [:]
    for i in 0 .. 3 {
        copies[to_text(i)] = target
        target["i" + to_text(i)] = i
    }
    console.write(show(copies["0"]) + show(copies["2"]) + show(target) + "\n")
    var twice = [1: target, 2: target]
    twice[1]["only_in_one"] = 1
    twice[2] = remove(twice[2], "t")
    console.write(show(twice[1]) + show(twice[2]) + show(target) + "\n")
}
