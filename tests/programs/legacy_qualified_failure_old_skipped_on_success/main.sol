module programs.legacy_qualified_failure_old_skipped_on_success

enum Failure { failed }

function checked(value: Int64) -> Int64 effects { fails<Failure> }
fails {
    Failure.failed when value / 0 > 0
    failed
}
{
    if value < 0 { fail Failure.failed }
    return value + 1
}

@entry
public function launch() -> Int64 effects { pure } {
    let value = try checked(41) recover { failed => 0 }
    return if value == 42 { 42 } else { 0 }
}
