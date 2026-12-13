module programs.contract_nested_violation

function inner(value: Int64) -> Int64 effects { pure }
requires { value >= 0 - 5 }
ensures { result < 100 }
{
    return value * 25
}

function outer(left: Int64, right: Int64) -> Int64 effects { pure }
ensures { result > 0 }
{
    return inner(left) + inner(right)
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return outer(a, b)
}
