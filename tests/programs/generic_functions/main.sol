module programs.generic_functions

record Point {
    x: Int64,
    y: Int64,
}

function identity<T>(value: T) -> T effects { pure } {
    return value
}

function first<A, B>(left: A, right: B) -> A effects { pure } {
    return left
}

function second<A, B>(left: A, right: B) -> B effects { pure } {
    return right
}

function swap<A, B>(left: A, right: B) -> (B, A) effects { pure } {
    return (identity(right), identity(left))
}

function nested<T>(value: T) -> T effects { pure } {
    return first(identity(value), 0)
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    let point = identity(Point { x = a, y = b })
    let swapped = swap(point.x, "label")
    var result = swapped.1 * 1000 + second("ignored", b) + nested(a) * 10
    if swapped.0 == identity("label") { result += 100000 }
    if nested(point) == point { result += 1000000 }
    if identity((a, Option.some(b))) == (a, Option.some(b)) { result += 10000000 }
    return result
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
