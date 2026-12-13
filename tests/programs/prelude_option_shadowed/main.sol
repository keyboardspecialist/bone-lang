module programs.prelude_option_shadowed

enum Option<T> {
    empty,
    full(value: T, weight: Int64),
}

function weigh(value: Option<Int64>) -> Int64 effects { pure } {
    return match value {
        empty => 0
        full(inner, weight) => inner * weight
    }
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return weigh(Option.full(a, b)) + weigh(Option.empty)
}
