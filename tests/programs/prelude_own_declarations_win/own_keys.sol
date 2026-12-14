module programs.prelude_own_declarations_win.own_keys

// The values instead of the keys.
function keys(m: Map<Text, Int64>) -> List<Int64> effects { pure } {
    var out: List<Int64> = []
    for (_, v) in m { out += [v] }
    return out
}

/// The value main prints.
public function launch(n: Int64) -> Int64 effects { pure } {
    let found = keys(["a": n, "b": 2])
    return found[0] * 10 + found[1]
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, n: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(n)) + "\n")
    return 0
}
