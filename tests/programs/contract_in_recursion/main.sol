module programs.contract_in_recursion

function countdown(value: Int64) -> Int64 effects { pure }
requires { value >= 0 }
ensures { result == 0 }
decreases { value }
{
    if value == 0 { return 0 } else { return countdown(value - 1) }
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return countdown(a) + b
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
