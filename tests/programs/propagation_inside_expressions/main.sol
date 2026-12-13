module programs.propagation_inside_expressions

function positive(value: Int64) -> Option<Int64> effects { pure } {
    if value > 0 { return some(value) }
    return none()
}

function sum(left: Int64, right: Int64) -> Option<Int64> effects { pure } {
    return some(positive(left)? + positive(right)? * 2)
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    if sum(a, b) == none() { return 0 - 1 }
    if sum(a, b) == some(a + b * 2) { return a + b * 2 }
    return 0
}
