module programs.map_generic_functions

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

record Point { x: Int64, y: Int64 }

// The keys whose value equals target, in insertion order.
function keys_with<K, V>(m: Map<K, V>, target: V) -> List<K> effects { pure } {
    var out: List<K> = []
    for (key, value) in m {
        if value == target { out += [key] }
    }
    return out
}

// The same map with keys and values swapped; later keys win.
function inverted<K, V>(m: Map<K, V>) -> Map<V, K> effects { pure }
ensures { length(result) <= length(m) }
{
    var out: Map<V, K> = [:]
    for (key, value) in m {
        out[value] = key
    }
    return out
}

function with_default<K, V>(m: Map<K, V>, key: K, otherwise: V) -> V effects { pure } {
    return match get(m, key) {
        some(value) => value
        none => otherwise
    }
}

function merged<K, V>(first: Map<K, V>, second: Map<K, V>) -> Map<K, V> effects { pure }
ensures { all (key, value) in second { result[key] == value } }
{
    var out = first
    for (key, value) in second {
        out[key] = value
    }
    return out
}

function tally<T>(items: List<T>) -> Map<T, Int64> effects { pure }
ensures { sum (_, n) in result { n } == length(items) }
{
    var counts: Map<T, Int64> = [:]
    for item in items {
        counts[item] = with_default(counts, item, 0) + 1
    }
    return counts
}

function show_ints(xs: List<Int64>) -> Text effects { pure } {
    var out = ""
    for x in xs { out += to_text(x) + " " }
    return out
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    let scores = [1: "low", 2: "high", 3: "low", 4: "mid"]
    console.write(show_ints(keys_with(scores, "low")) + "\n")
    let by_name = inverted(scores)
    console.write(to_text(by_name["low"]) + " " + to_text(by_name["high"]) + " " + to_text(length(by_name)) + "\n")
    console.write(to_text(with_default(by_name, "none", 0)) + " " + to_text(with_default(by_name, "mid", 0)) + "\n")
    let points = tally([Point { x = 1, y = 1 }, Point { x = 0, y = 1 }, Point { x = 1, y = 1 }])
    console.write(to_text(points[Point { x = 1, y = 1 }]) + " " + to_text(length(points)) + "\n")
    let words = tally(["b", "a", "b", "c", "b"])
    for (word, n) in words { console.write(word + "=" + to_text(n) + " ") }
    console.write("\n")
    let m = merged(["a": [1], "b": [2]], ["b": [], "c": [3, 3]])
    for (key, values) in m { console.write(key + to_text(length(values)) + " ") }
    console.write("\n")
    let nested = tally([["x": 1], ["x": 1], [:]])
    console.write(to_text(nested[["x": 1]]) + to_text(nested[[:]]) + "\n")
}
