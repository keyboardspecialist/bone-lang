module programs.legacy_qualified_failure_body_divides_by_zero

enum Failure { failed }

function checked() -> Int64 effects { fails<Failure> }
fails {
    Failure.failed when false
    failed
}
{
    let failed = 1 / 0
    fail Failure.failed
}

@entry
public function launch() -> Int64 effects { pure } {
    let value = try checked() recover { failed => 42 }
    return if value == 42 { 42 } else { 0 }
}
