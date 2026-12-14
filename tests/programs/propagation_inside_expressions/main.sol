module programs.propagation_inside_expressions

function positive(value: Int64) -> Option<Int64> effects { pure } {
    if value > 0 { return Option.some(value) }
    return Option.none
}

function or_stop(value: Option<Int64>, fallback: Int64) -> Int64 effects { pure } {
    return match value {
        some(inner) => inner
        none => fallback
    }
}

function sum(left: Int64, right: Int64) -> Option<Int64> effects { pure } {
    return Option.some((match positive(left) {
        some(inner) => inner
        none => { return Option.none }
    }) + or_stop(positive(right), 0) * 2 + (match positive(right) {
        some(_) => 0
        none => { return Option.none }
    }))
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    if sum(a, b) == Option.none { return 0 - 1 }
    if sum(a, b) == Option.some(a + b * 2) { return a + b * 2 }
    return 0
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
