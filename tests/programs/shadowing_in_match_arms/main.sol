module programs.shadowing_in_match_arms

enum Pair {
    both(left: Int64, right: Int64),
    one(value: Int64),
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    let value = a
    let pair = if b > 0 { Pair.both(a, b) } else { Pair.one(a * 2) }
    let result = match pair {
        both(value, other) => value * 100 + other
        one(value) => value
    }
    return result * 10 + value
}
