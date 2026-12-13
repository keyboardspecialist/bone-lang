module programs.legacy_qualified_old_satisfied

enum Failure { failed }

function checked(value: Int64) -> Int64 effects { fails<Failure> }
ensures { result == old(value) + 1 }
{
    return value + 1
}

@entry
public function launch() -> Int64 effects { pure } {
    let value = try checked(41) recover { failed => 0 }
    return if value == 42 { 42 } else { 0 }
}
