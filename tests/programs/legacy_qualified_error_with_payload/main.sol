module programs.legacy_qualified_error_with_payload

enum Failure { failed(code: Int64) }

function checked(failing: Bool) -> Int64 effects { fails<Failure> }
ensures { result == 42 }
fails { failed(code) when failing }
{
    if failing { fail Failure.failed(7) }
    return 42
}

@entry
public function launch() -> Int64 effects { pure } {
    let value = try checked(false) recover { failed(code) => code }
    let payload = try checked(true) recover { failed(code) => code }
    return if value == 42 && payload == 7 { 42 } else { 0 }
}
