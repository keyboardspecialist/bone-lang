module programs.inout_scalar

function bump(value: inout Int64, amount: Int64) -> () effects { pure } {
    value += amount
}

function bump_twice(value: inout Int64, amount: Int64) -> Int64 effects { pure } {
    bump(inout value, amount)
    bump(inout value, amount)
    return value
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var counter = a
    let seen = bump_twice(inout counter, b)
    bump(inout counter, 1)
    return counter * 1000 + seen
}

@entry
public function main(console: capability Console, a: Int64, b: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(a, b)) + "\n")
    return 0
}
