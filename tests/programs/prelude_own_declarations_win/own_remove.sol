module programs.prelude_own_declarations_win.own_remove

// Counts what would be removed instead of removing it.
function remove(m: Map<Text, Int64>, key: Text) -> Int64 effects { pure } {
    return count (k, _) in m { k == key }
}

/// The value main prints.
public function launch(n: Int64) -> Int64 effects { pure } {
    let m = ["a": n]
    return remove(m, "a") * 10 + length(m)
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
