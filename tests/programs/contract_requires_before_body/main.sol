module programs.contract_requires_before_body

function strict(value: Int64, divisor: Int64) -> Int64 effects { pure }
requires { value > 0 }
{
    return value / divisor
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return strict(a, b)
}
