module programs.contract_requires_multiple

function ratio(numerator: Int64, denominator: Int64) -> Int64 effects { pure }
requires {
    numerator >= 0
    denominator != 0
    numerator >= denominator
}
{
    return numerator / denominator
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return ratio(a, b)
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
