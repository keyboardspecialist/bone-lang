module programs.contract_old_two_snapshots

function difference(first: Int64, second: Int64) -> Int64 effects { pure }
ensures { result == old(first) - old(second) }
{
    return first - second
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return difference(a, b)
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
