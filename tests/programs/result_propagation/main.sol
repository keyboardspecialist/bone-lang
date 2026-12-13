module programs.result_propagation

enum Failure {
    zero_divisor,
    negative,
}

function divide(left: Int64, right: Int64) -> Result<Int64, Failure> effects { pure } {
    if right == 0 { return err(Failure.zero_divisor) }
    return ok(left / right)
}

function root(value: Int64) -> Result<Int64, Failure> effects { pure } {
    if value < 0 { return err(Failure.negative) }
    var guess = 0
    while (guess + 1) * (guess + 1) <= value decreases { value - guess } {
        guess += 1
    }
    return ok(guess)
}

function compute(left: Int64, right: Int64) -> Result<Int64, Failure> effects { pure } {
    let quotient = divide(left, right)?
    let squared = root(quotient)?
    return ok(squared + 1)
}

function code(value: Result<Int64, Failure>) -> Int64 effects { pure } {
    if value == err(Failure.zero_divisor) { return 0 - 1 }
    if value == err(Failure.negative) { return 0 - 2 }
    if value == ok(4) { return 4 }
    return 0
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return code(compute(a, b))
}
