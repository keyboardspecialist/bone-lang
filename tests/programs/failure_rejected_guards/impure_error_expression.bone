module programs.failure_rejected_guards.impure_error_expression

capability Counter {
    function count() -> Int64 effects { counter.count<Self> }
}

enum Problem {
    bad(code: Int64),
}

function counted(counter: borrow capability Counter) -> Int64
effects { counter.count<counter> } {
    return counter.count()
}

// The error expression calls a function with a capability effect.
function checked(counter: borrow capability Counter, value: Int64) -> Int64
effects { counter.count<counter>, fails<Problem> }
fails { Problem.bad(counted(counter)) when value < 0 }
{
    return value
}

// The same call in requires, for comparison.
function required(counter: borrow capability Counter, value: Int64) -> Int64
effects { counter.count<counter> }
requires { counted(counter) < value }
{
    return value
}

@entry
public function launch(counter: capability Counter) -> Int64
effects { counter.count<counter> } {
    return 0
}
