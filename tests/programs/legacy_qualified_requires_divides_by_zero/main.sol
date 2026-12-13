module programs.legacy_qualified_requires_divides_by_zero

enum Failure { failed }

function checked() -> Int64 effects { fails<Failure> }
requires { 1 / 0 > 0 }
ensures { result / 0 > 0 }
{
    return 42
}

@entry
public function launch() -> Int64 effects { pure } {
    let value = try checked() recover { failed => 0 }
    return if value == 42 { 42 } else { 0 }
}
