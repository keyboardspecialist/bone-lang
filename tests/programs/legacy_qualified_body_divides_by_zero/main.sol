module programs.legacy_qualified_body_divides_by_zero

enum Failure { failed }

function checked() -> Int64 effects { fails<Failure> }
ensures { false }
{
    let failed = 1 / 0
    return failed
}

@entry
public function launch() -> Int64 effects { pure } {
    let value = try checked() recover { failed => 0 }
    return if value == 42 { 42 } else { 0 }
}
