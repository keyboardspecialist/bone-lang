module programs.legacy_qualified_old_three_parameters

enum Failure { failed }

function checked(first: Int64, second: Int64, third: Int64) -> Int64
effects { fails<Failure> }
ensures { result == old(first) + old(second) + old(third) }
{
    return first + second + third
}

@entry
public function launch() -> Int64 effects { pure } {
    let value = try checked(10, 20, 12) recover { failed => 0 }
    return if value == 42 { 42 } else { 0 }
}
