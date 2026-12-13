module programs.legacy_qualified_via_function_value

enum Failure { failed }

function checked(value: Int64) -> Int64 effects { fails<Failure> }
ensures { result == value }
{
    return value
}

@entry
public function launch() -> Int64 effects { pure } {
    let callback = checked
    let value = try callback(42) recover { failed => 0 }
    return if value == 42 { 42 } else { 0 }
}
