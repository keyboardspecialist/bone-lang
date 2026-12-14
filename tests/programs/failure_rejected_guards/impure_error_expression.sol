module programs.failure_rejected_guards.impure_error_expression

capability Arguments {
    function count() -> Int64 effects { process.arguments.count<Self> }
}

enum Problem {
    bad(code: Int64),
}

function counted(arguments: borrow capability Arguments) -> Int64
effects { process.arguments.count<arguments> } {
    return arguments.count()
}

// The error expression calls a function with a capability effect.
function checked(arguments: borrow capability Arguments, value: Int64) -> Int64
effects { process.arguments.count<arguments>, fails<Problem> }
fails { Problem.bad(counted(arguments)) when value < 0 }
{
    return value
}

// The same call in requires, for comparison.
function required(arguments: borrow capability Arguments, value: Int64) -> Int64
effects { process.arguments.count<arguments> }
requires { counted(arguments) < value }
{
    return value
}

@entry
public function launch(arguments: capability Arguments) -> Int64
effects { process.arguments.count<arguments> } {
    return 0
}
