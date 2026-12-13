module programs.option_values

function find(key: Int64) -> Option<Int64> effects { pure } {
    if key > 0 { return some(key * 2) }
    return none()
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var result = 0
    if find(a) == some(b) { result += 1 }
    if find(a) == none() { result += 10 }
    if find(a) != find(b) { result += 100 }
    if some(some(a)) == some(some(a)) { result += 1000 }
    if some(none()) != some(some(a)) { result += 10000 }
    return result
}
