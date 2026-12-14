module programs.contract_ensures_predicate_failure

function scaled(value: Int64, factor: Int64) -> Int64 effects { pure }
ensures { result / factor == value }
{
    return value * factor
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return scaled(a, b)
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
