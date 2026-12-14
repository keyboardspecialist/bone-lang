module programs.stage1_function_var_reassigned

// A var holding a named function can be given another function of the same
// signature, and keeps working after each reassignment.

function double(x: Int64) -> Int64 effects { pure } { return x * 2 }

function increment(x: Int64) -> Int64 effects { pure } { return x + 1 }

function negate(x: Int64) -> Int64 effects { pure } { return 0 - x }

@entry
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
