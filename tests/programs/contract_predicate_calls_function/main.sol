module programs.contract_predicate_calls_function

function even(value: Int64) -> Bool effects { pure } {
    return value % 2 == 0
}

function nonnegative(value: Int64) -> Bool effects { pure } {
    return value >= 0
}

function next_even(value: Int64) -> Int64 effects { pure }
requires { nonnegative(value) }
ensures { even(result) && result >= old(value) }
{
    if even(value) { return value } else { return value + 1 }
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return next_even(a) + b
}
