module programs.shadowing_in_match_arms

enum Pair {
    both(left: Int64, right: Int64),
    one(value: Int64),
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    let value = a
    let pair = if b > 0 { Pair.both(a, b) } else { Pair.one(a * 2) }
    let result = match pair {
        both(value, other) => value * 100 + other
        one(value) => value
    }
    return result * 10 + value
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
