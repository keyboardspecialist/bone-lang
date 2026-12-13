module programs.legacy_qualified_with_propagation

enum Failure { failed }

function source(value: Int64) -> Int64 effects { fails<Failure> } {
    if value < 0 { fail Failure.failed }
    return value
}

function checked(value: Int64) -> Int64
effects { fails<Failure> }
ensures { result > 0 }
fails { failed }
{
    let item = try source(value)
    return item
}

@entry
public function launch() -> Int64 effects { pure } {
    let value = try checked(42) recover { failed => 0 }
    return if value == 42 { 42 } else { 0 }
}
