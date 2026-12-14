module programs.stage1_function_var_reassigned

// A var holding a named function can be given another function of the same
// signature, and keeps working after each reassignment.

function double(x: Int64) -> Int64 effects { pure } { return x * 2 }

function increment(x: Int64) -> Int64 effects { pure } { return x + 1 }

function negate(x: Int64) -> Int64 effects { pure } { return 0 - x }

/// The value main prints.
public function launch(a: Int64, choice: Int64) -> Int64 effects { pure } {
    var op = double
    let first = op(a)
    op = increment
    let second = op(a)
    if choice > 0 { op = negate }
    let saved = op
    op = double
    return first * 10000 + second * 100 + saved(a) + op(op(1))
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, a: Int64, choice: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(a, choice)) + "\n")
    return 0
}
