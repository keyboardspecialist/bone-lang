module programs.legacy_qualified_requires_false

enum Failure { failed }

function checked() -> Int64 effects { fails<Failure> }
requires { false }
ensures { result / 0 > 0 }
{
    return 42
}

@entry
public function launch() -> Int64 effects { pure } {
    let value = try checked() recover { failed => 0 }
    return if value == 42 { 42 } else { 0 }
}
