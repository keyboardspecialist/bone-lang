module programs.contract_unit_function

function check(low: Int64, high: Int64) -> () effects { pure }
requires { low <= high }
ensures { result == () }
{
    ()
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    check(a, b)
    return a + b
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
