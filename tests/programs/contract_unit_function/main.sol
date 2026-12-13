module programs.contract_unit_function

function check(low: Int64, high: Int64) -> () effects { pure }
requires { low <= high }
ensures { result == () }
{
    ()
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    check(a, b)
    return a + b
}
