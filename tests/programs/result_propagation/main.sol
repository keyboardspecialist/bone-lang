module programs.result_propagation

enum Failure {
    zero_divisor,
    negative,
}

function divide(left: Int64, right: Int64) -> Int64 effects { fails<Failure> } {
    if right == 0 { fail Failure.zero_divisor }
    return left / right
}

function root(value: Int64) -> Int64 effects { fails<Failure> } {
    if value < 0 { fail Failure.negative }
    var guess = 0
    while (guess + 1) * (guess + 1) <= value decreases { value - guess } {
        guess += 1
    }
    return guess
}

function compute(left: Int64, right: Int64) -> Int64 effects { fails<Failure> } {
    let quotient = try divide(left, right)
    let squared = try root(quotient)
    return squared + 1
}

function code(left: Int64, right: Int64) -> Int64 effects { pure } {
    let value = try compute(left, right) recover {
        zero_divisor => { return 0 - 1 }
        negative => { return 0 - 2 }
    }
    if value == 4 { return 4 }
    return 0
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return code(a, b)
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
