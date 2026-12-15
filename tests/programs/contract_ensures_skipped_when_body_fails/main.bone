module programs.contract_ensures_skipped_when_body_fails

enum Failure { failed }

function checked(value: Int64, failing: Bool) -> Int64 effects { fails<Failure> }
ensures { old(value) / 0 > 0 }
{
    if failing { fail Failure.failed }
    return value
}

@entry
public function launch() -> Int64 effects { pure } {
    let value = try checked(7, true) recover { failed => 0 - 1 }
    return if value == 0 - 1 { 42 } else { 0 }
}
