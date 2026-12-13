module programs.contract_requires_predicate_failure

function guarded(numerator: Int64, denominator: Int64) -> Int64 effects { pure }
requires { numerator / denominator > 0 }
{
    return numerator / denominator
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return guarded(a, b)
}
