module programs.order_arguments_before_callee_contract

function positive(value: Int64) -> Int64 effects { pure }
requires { value > 0 }
{
    return value
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return positive(100 / b + a)
}
