module programs.contract_requires

function root(value: Int64) -> Int64 effects { pure }
requires { value >= 0 }
{
    var guess = 0
    while (guess + 1) * (guess + 1) <= value decreases { value - guess } {
        guess += 1
    }
    return guess
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return root(a) + b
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
