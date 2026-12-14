module programs.parameter_contract_sees_entry_value

record Box {
    value: Int64,
}

function doubled(box: Box) -> Int64 effects { pure }
ensures { result == box.value * 2 }
{
    var local = box
    local.value *= 2
    return local.value
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return doubled(Box { value = a }) + b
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
