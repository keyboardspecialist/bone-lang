module programs.parameter_contract_sees_entry_value

record Box {
    value: Int64,
}

function doubled(box: Box) -> Int64 effects { pure }
ensures { result == box.value * 2 }
{
    modify box {
        box.value *= 2
    }
    return box.value
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return doubled(Box { value = a }) + b
}
