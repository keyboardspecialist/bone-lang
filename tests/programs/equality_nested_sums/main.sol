module programs.equality_nested_sums

enum Failure {
    missing,
    invalid(code: Int64),
}

enum Outcome<T, E> {
    ok(value: T),
    err(error: E),
}

function lookup(key: Int64) -> Option<Outcome<(Int64, Text), Failure>> effects { pure } {
    if key == 0 { return Option.none }
    if key == 1 { return Option.some(Outcome.err(Failure.missing)) }
    if key == 2 { return Option.some(Outcome.err(Failure.invalid(7))) }
    return Option.some(Outcome.ok((key, "found")))
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var result = 0
    if lookup(a) == lookup(b) { result += 1 }
    if lookup(a) != Option.none { result += 10 }
    if lookup(a) == Option.some(Outcome.err(Failure.invalid(7))) { result += 100 }
    if lookup(a) == Option.some(Outcome.ok((a, "found"))) { result += 1000 }
    if (lookup(a), lookup(b)) == (lookup(b), lookup(a)) { result += 10000 }
    return result
}
