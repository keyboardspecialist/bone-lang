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

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return root(a) + b
}
