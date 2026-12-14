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

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return next_even(a) + b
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
