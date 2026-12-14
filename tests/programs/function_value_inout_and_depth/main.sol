module programs.function_value_inout_and_depth

function bump(value: inout Int64) -> () effects { pure } {
    value += 1
}

function bump_by_two(value: inout Int64) -> () effects { diverge } {
    let first = bump
    first(value)
    let second = bump
    second(value)
}

function descend(remaining: Int64) -> Int64 effects { pure } decreases { remaining } {
    if remaining == 0 { return 0 }
    let next = descend
    return 1 + next(remaining - 1)
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { diverge } {
    var counter = a
    let callback = bump_by_two
    callback(counter)
    return counter * 1000000 + descend(b)
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, a: Int64, b: Int64) -> Int64
effects { console.write<console>, diverge } {
    console.write(to_text(launch(a, b)) + "\n")
    return 0
}
