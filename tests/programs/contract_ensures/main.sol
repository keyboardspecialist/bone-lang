module programs.contract_ensures

function clamp(value: Int64, limit: Int64) -> Int64 effects { pure }
ensures {
    result <= limit
    result >= 0
}
{
    if value > limit { return limit } else { return value }
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return clamp(a, b)
}
