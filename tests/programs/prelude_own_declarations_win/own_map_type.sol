module programs.prelude_own_declarations_win.own_map_type

enum Map {
    empty,
    single(key: Text, value: Int64),
}

/// The value main prints.
public function launch(n: Int64) -> Int64 effects { pure } {
    let tiny = Map.single("k", n)
    let real = ["k": n]
    return match tiny {
        single(key, value) => value + real[key]
        empty => 0
    }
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
