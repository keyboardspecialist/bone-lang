module programs.prelude_own_declarations_win.own_map_type

enum Map {
    empty,
    single(key: Text, value: Int64),
}

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    let tiny = Map.single("k", n)
    let real = ["k": n]
    return match tiny {
        single(key, value) => value + real[key]
        empty => 0
    }
}
