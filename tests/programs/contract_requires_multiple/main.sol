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

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return ratio(a, b)
}
