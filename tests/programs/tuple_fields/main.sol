module programs.tuple_fields

function swap(pair: (Int64, Int64)) -> (Int64, Int64) effects { pure } {
    return (pair.1, pair.0)
}

function nested(value: Int64) -> ((Int64, Bool), Text) effects { pure } {
    return ((value, value > 0), "label")
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    let swapped = swap((a, b))
    let deep = nested(swapped.0)
    var result = swapped.0 * 100 + swapped.1
    if deep.0.1 { result += 10000 }
    if deep.1 == "label" { result += 100000 }
    return result + deep.0.0 * 1000000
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
