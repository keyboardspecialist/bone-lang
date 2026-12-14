module programs.legacy_qualified_failure_old_body_divides_by_zero

enum Failure { failed }

function checked(value: Int64) -> Int64 effects { fails<Failure> }
fails { Failure.failed when value == 42 }
{
    let failed = value / 0
    return failed
}

@entry
public function launch() -> Int64 effects { pure } {
    let value = try checked(42) recover { failed => 42 }
    return if value == 42 { 42 } else { 0 }
}
