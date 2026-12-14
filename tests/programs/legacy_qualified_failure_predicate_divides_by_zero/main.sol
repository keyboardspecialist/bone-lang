module programs.legacy_qualified_failure_predicate_divides_by_zero

enum Failure { failed }

function checked(failing: Bool) -> Int64 effects { fails<Failure> }
fails {
    Failure.failed when 1 / 0 > 0
    failed
}
{
    if failing { fail Failure.failed }
    return 42
}

@entry
public function launch() -> Int64 effects { pure } {
    let value = try checked(true) recover { failed => 0 - 1 }
    return if value == 0 - 1 { 42 } else { 0 }
}
