module programs.contract_old_expression

function spread(low: Int64, width: Int64) -> Int64 effects { pure }
ensures { result == old(low + width) * 2 }
{
    let unused = 100 / (low + width)
    return (low + width) * 2
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return spread(a, b)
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
