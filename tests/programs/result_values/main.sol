module programs.result_values

enum Failure {
    negative,
    too_large(limit: Int64),
}

enum Outcome<T, E> {
    ok(value: T),
    err(error: E),
}

function check(value: Int64, limit: Int64) -> Outcome<Int64, Failure> effects { pure } {
    if value < 0 { return Outcome.err(Failure.negative) }
    if value > limit { return Outcome.err(Failure.too_large(limit)) }
    return Outcome.ok(value)
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var result = 0
    if check(a, b) == Outcome.ok(a) { result += 1 }
    if check(a, b) == Outcome.err(Failure.negative) { result += 10 }
    if check(a, b) == Outcome.err(Failure.too_large(b)) { result += 100 }
    if check(a, b) != Outcome.err(Failure.too_large(b + 1)) { result += 1000 }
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
