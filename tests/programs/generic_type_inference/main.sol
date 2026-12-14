module programs.generic_type_inference

record Box<T> {
    value: T,
}

record Pair<A, B> {
    left: A,
    right: B,
}

enum Either<L, R> {
    left(value: L),
    right(value: R),
}

function unbox(box: Box<Int64>) -> Int64 effects { pure } {
    return box.value
}

function side(value: Either<Int64, Text>) -> Int64 effects { pure } {
    return match value {
        left(number) => number
        right(_) => 0 - 1
    }
}

function from_return(flag: Bool, value: Int64) -> Either<Int64, Text> effects { pure } {
    if flag { return Either.left(value) }
    return Either.right("none")
}

function from_branches(flag: Bool, value: Int64) -> Int64 effects { pure } {
    let chosen = if flag { Option.none } else { Option.some(value) }
    let matched = match flag {
        true => Option.none
        false => Option.some(value + 1)
    }
    if chosen == matched { return 0 }
    return match matched {
        some(inner) => inner
        none => 0 - 1
    }
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    let from_payload = Box { value = a }
    let nested = Pair { left = Box { value = a }, right = Option.some("text") }
    let annotated: Either<Int64, Text> = Either.right("annotated")
    let absent: Option<Box<Int64>> = Option.none
    var slot: Pair<Option<Int64>, Bool> = Pair { left = Option.some(a), right = false }
    slot = Pair { left = Option.none, right = a > b }
    var result = unbox(from_payload) * 1000000
    result += unbox(Box { value = b }) * 10000
    result += side(Either.left(a)) * 100
    if side(annotated) == 0 - 1 { result += 10 }
    if nested.right == Option.some("text") { result += 20 }
    if Option.none == absent { result += 40 }
    let differs = Pair { left = 1, right = Option.none } != Pair { left = 1, right = Option.some(a) }
    if slot.left == Option.none && differs { result += 1 }
    return result + side(from_return(a > b, a)) + from_branches(a > b, b)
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
