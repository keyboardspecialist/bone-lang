module programs.legacy_qualified_failure_old_predicate_divides_by_zero

enum Failure { failed }

function checked(value: Int64, failing: Bool) -> Int64 effects { fails<Failure> }
fails {
    Failure.failed when value == value / 0
    failed
}
{
    if failing { fail Failure.failed }
    return value + 1
}

@entry
public function launch() -> Int64 effects { pure } {
    let value = try checked(41, true) recover { failed => 42 }
    return if value == 42 { 42 } else { 0 }
}
