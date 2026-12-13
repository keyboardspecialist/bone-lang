module programs.option_values

function find(key: Int64) -> Option<Int64> effects { pure } {
    if key > 0 { return Option.some(key * 2) }
    return Option.none
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var result = 0
    if find(a) == Option.some(b) { result += 1 }
    if find(a) == Option.none { result += 10 }
    if find(a) != find(b) { result += 100 }
    if Option.some(Option.some(a)) == Option.some(Option.some(a)) { result += 1000 }
    if Option.some(Option.none) != Option.some(Option.some(a)) { result += 10000 }
    return result
}
