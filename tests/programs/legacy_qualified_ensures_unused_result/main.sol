module programs.legacy_qualified_ensures_unused_result

enum Failure { failed }

function checked(value: Int64) -> Int64
effects { fails<Failure> }
ensures { result == old(value) }
{
    if value < 0 { fail Failure.failed }
    return value
}

@entry
public function launch() -> Int64 effects { pure } {
    let ignored = try checked(42) recover { failed => 0 }
    return 42
}
