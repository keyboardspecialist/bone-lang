module programs.contract_requires_then_snapshot

function guarded(value: Int64, divisor: Int64) -> Int64 effects { pure }
requires { value > 0 }
ensures { result == old(value / divisor) }
{
    return value / divisor
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return guarded(a, b)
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
