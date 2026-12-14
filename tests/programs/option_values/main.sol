module programs.option_values

function find(key: Int64) -> Option<Int64> effects { pure } {
    if key > 0 { return Option.some(key * 2) }
    return Option.none
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var result = 0
    if find(a) == Option.some(b) { result += 1 }
    if find(a) == Option.none { result += 10 }
    if find(a) != find(b) { result += 100 }
    if Option.some(Option.some(a)) == Option.some(Option.some(a)) { result += 1000 }
    if Option.some(Option.none) != Option.some(Option.some(a)) { result += 10000 }
    return result
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, a: Int64, b: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(a, b)) + "\n")
    return 0
}
