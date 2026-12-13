module programs.legacy_qualified_clause_order

enum Failure { failed }

function checked(value: Int64, failing: Bool) -> Int64
effects { fails<Failure> }
requires { value > 0 }
ensures {
    true
    result == value
    result > 0
}
fails {
    failed when failing
    failed
    failed when value > 0 && failing
}
{
    if failing { fail Failure.failed }
    return value
}

@entry
public function launch() -> Int64 effects { pure } {
    let good = try checked(42, false) recover { failed => 0 }
    let refused = try checked(42, true) recover { failed => 0 - 1 }
    return if good == 42 && refused == 0 - 1 { 42 } else { 0 }
}
