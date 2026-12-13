module programs.contract_requires_then_snapshot

function guarded(value: Int64, divisor: Int64) -> Int64 effects { pure }
requires { value > 0 }
ensures { result == old(value / divisor) }
{
    return value / divisor
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return guarded(a, b)
}
