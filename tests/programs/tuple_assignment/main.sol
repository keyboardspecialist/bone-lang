module programs.tuple_assignment


/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var state = (a, (b, false), 0)
    state.0 += 10
    state.1.0 = state.0 * 2
    state.1.1 = true
    state.2 -= 1
    var result = state.0 * 10000 + state.1.0 * 10 + state.2
    if state.1.1 { result += 500000 }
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
