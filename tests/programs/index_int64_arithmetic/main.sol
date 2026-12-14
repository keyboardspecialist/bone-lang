module programs.index_int64_arithmetic

// Int64 extremes as elements and inside index expressions: overflow in an
// index or in a compound assignment to an element is the usual overflow
// defect, located at the arithmetic.

/// The value main prints.
public function launch(which: Int64, a: Int64) -> Int64 effects { pure } {
    var xs = [1, 9223372036854775807, -9223372036854775807 - 1]
    if which == 0 { return xs[a + 1] }
    if which == 1 {
        xs[1] += a
        return xs[1]
    }
    if which == 2 {
        xs[2] -= a
        return xs[2]
    }
    if which == 3 {
        xs[xs[0]] = xs[xs[0] + a]
        return xs[1]
    }
    var total = a
    for x in xs { total += x }
    return total
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, which: Int64, a: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(which, a)) + "\n")
    return 0
}
