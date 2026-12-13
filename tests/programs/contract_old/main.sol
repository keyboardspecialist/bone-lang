module programs.contract_old

function grow(value: Int64, step: Int64) -> Int64 effects { pure }
ensures { result >= old(value) }
{
    return value + step
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return grow(a, b)
}
