module programs.option_propagation

function half(value: Int64) -> Option<Int64> effects { pure } {
    if value % 2 == 0 { return Option.some(value / 2) }
    return Option.none
}

function quarter(value: Int64) -> Option<Int64> effects { pure } {
    let first = match half(value) {
        some(inner) => inner
        none => { return Option.none }
    }
    return match half(first) {
        some(second) => Option.some(second)
        none => Option.none
    }
}

function describe(value: Option<Int64>) -> Int64 effects { pure } {
    if value == Option.none { return 0 - 1 }
    if value == Option.some(0) { return 0 }
    return 1
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    if quarter(a) == Option.some(b) { return 100 }
    return describe(quarter(a))
}
