module programs.value_semantics_moves.generic_data

record Box<T> {
    value: T,
}

record Point {
    x: Int64,
    y: Int64,
}

function same<T>(left: T, right: T) -> Bool effects { pure } {
    return left == right
}

function twice<T>(value: T) -> (T, T) effects { pure } {
    return (value, value)
}

function count_equal<T>(a: T, b: T, c: T) -> Int64 effects { pure } {
    var count = 0
    if a == b { count += 1 }
    if b == c { count += 1 }
    if a != c { count += 10 }
    let again = a
    if same(again, a) { count += 100 }
    return count
}

function boxed<T>(value: T) -> Box<T> effects { pure } {
    let box = Box { value = value }
    let copy = box
    if copy == box { return copy }
    return box
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    let pair = twice(Point { x = a, y = b })
    var total = count_equal(a, b, a)
    if same(pair.0, pair.1) { total += 1000 }
    if same(Option.some("x"), Option.some("x")) { total += 10000 }
    let expected = Box { value = pair }
    if boxed(pair) == expected { total += 100000 }
    return total + count_equal((a, "t"), (b, "t"), (a, "u")) * 1000000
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
