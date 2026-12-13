module programs.option_propagation

function half(value: Int64) -> Option<Int64> effects { pure } {
    if value % 2 == 0 { return some(value / 2) }
    return none()
}

function quarter(value: Int64) -> Option<Int64> effects { pure } {
    let first = half(value)?
    let second = half(first)?
    return some(second)
}

function describe(value: Option<Int64>) -> Int64 effects { pure } {
    if value == none() { return 0 - 1 }
    if value == some(0) { return 0 }
    return 1
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    if quarter(a) == some(b) { return 100 }
    return describe(quarter(a))
}
