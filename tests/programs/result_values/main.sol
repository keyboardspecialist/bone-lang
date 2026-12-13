module programs.result_values

enum Failure {
    negative,
    too_large(limit: Int64),
}

function check(value: Int64, limit: Int64) -> Result<Int64, Failure> effects { pure } {
    if value < 0 { return err(Failure.negative) }
    if value > limit { return err(Failure.too_large(limit)) }
    return ok(value)
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var result = 0
    if check(a, b) == ok(a) { result += 1 }
    if check(a, b) == err(Failure.negative) { result += 10 }
    if check(a, b) == err(Failure.too_large(b)) { result += 100 }
    if check(a, b) != err(Failure.too_large(b + 1)) { result += 1000 }
    return result
}
