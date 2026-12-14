module programs.prelude_own_declarations_win.own_get

// Returns a default instead of an Option.
function get(m: Map<Text, Int64>, key: Text) -> Int64 effects { pure } {
    for (k, v) in m {
        if k == key { return v }
    }
    return -1
}

/// The value main prints.
public function launch(n: Int64) -> Int64 effects { pure } {
    let m = ["a": n]
    return get(m, "a") * 100 + get(m, "b")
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
