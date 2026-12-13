module programs.legacy_qualified_multi_variant_error

enum Failure { first, second }

function checked(failing: Bool) -> Int64 effects { fails<Failure> }
ensures { result == 42 }
{
    if failing { fail Failure.second }
    return 42
}

@entry
public function launch() -> Int64 effects { pure } {
    let value = try checked(false) recover {
        first => 1
        second => 2
    }
    return if value == 42 { 42 } else { 0 }
}
