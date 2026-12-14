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

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return weigh(Option.full(a, b)) + weigh(Option.empty)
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
