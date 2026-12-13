module programs.legacy_qualified_old_body_divides_by_zero

enum Failure { failed }

function checked(value: Int64) -> Int64 effects { fails<Failure> }
ensures { result == old(value) }
{
    let quotient = value / 0
    return quotient
}

@entry
public function launch() -> Int64 effects { pure } {
    let value = try checked(42) recover { failed => 0 }
    return if value == 42 { 42 } else { 0 }
}
