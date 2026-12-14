module programs.legacy_qualified_direct_and_indirect_calls

enum Failure { failed }

function checked(value: Int64) -> Int64 effects { fails<Failure> }
ensures { result == value }
fails { Failure.failed when value < 0 }
{
    return value
}

@entry
public function launch() -> Int64 effects { pure } {
    let direct = try checked(20) recover { failed => 0 }
    let callback = checked
    let indirect = try callback(22) recover { failed => 0 }
    let refused = try callback(0 - 1) recover { failed => 0 - 1 }
    return if direct == 20 && indirect == 22 && refused == 0 - 1 { 42 } else { 0 }
}
