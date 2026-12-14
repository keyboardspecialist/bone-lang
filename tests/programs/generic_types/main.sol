module programs.generic_types

record Box<T> {
    value: T,
    label: Text,
}

enum Maybe<T> {
    just(value: T),
    nothing,
}

record Pair<A, B> {
    left: A,
    right: B,
}

function number_or(value: Maybe<Int64>, fallback: Int64) -> Int64 effects { pure } {
    return match value {
        just(inner) => inner
        nothing => fallback
    }
}

function is_text(value: Maybe<Text>, expected: Text) -> Bool effects { pure } {
    return match value {
        just(inner) => inner == expected
        nothing => false
    }
}

function wrap<T>(value: T) -> Box<Maybe<T>> effects { pure } {
    return Box<Maybe<T>> { value = Maybe<T>.just(value), label = "wrapped" }
}

function flip<A, B>(pair: Pair<A, B>) -> Pair<B, A> effects { pure } {
    return Pair<B, A> { left = pair.right, right = pair.left }
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    let number = wrap(a)
    let text = wrap("text")
    let empty = Maybe<Int64>.nothing
    let flipped = flip(Pair<Int64, Bool> { left = b, right = a > b })
    var result = 0
    if wrap(a) == wrap(a) { result += 100000 }
    if wrap(a) != wrap(b) { result += 1000000 }
    if flipped == (Pair<Bool, Int64> { left = a > b, right = b }) { result += 10000000 }
    if wrap("text").label == wrap(a).label { result += 100000000 }
    if is_text(text.value, "text") { result += 10000 }
    return result + number_or(number.value, 0) * 100 + number_or(empty, b)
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
