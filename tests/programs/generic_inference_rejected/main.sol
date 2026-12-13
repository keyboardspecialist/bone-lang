module programs.generic_inference_rejected

record Pair<A, B> {
    left: A,
    right: B,
}

enum Either<L, R> {
    left(value: L),
    right(value: R),
}

function identity<T>(value: T) -> T effects { pure } {
    return value
}

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    let unknown = Option.none
    let half = Either.left(a)
    let nested = Option.some(Option.none)
    let pair = Pair { left = a, right = Option.none }
    let generic = identity(Option.none)
    let annotated: Option<Int64> = Option.some("text")
    if Option.none == Option.none { return 1 }
    return a
}
