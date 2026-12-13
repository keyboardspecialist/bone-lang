module programs.contract_ensures_predicate_failure

function scaled(value: Int64, factor: Int64) -> Int64 effects { pure }
ensures { result / factor == value }
{
    return value * factor
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return scaled(a, b)
}
