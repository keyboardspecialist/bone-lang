module programs.legacy_qualified_ensures_unused_error

enum Failure { failed }

function checked(value: Int64, failing: Bool) -> Int64
effects { fails<Failure> }
ensures { result / 0 > 0 }
fails { failed when failing }
{
    if failing { fail Failure.failed }
    return value
}

@entry
public function launch() -> Int64 effects { pure } {
    let ignored = try checked(42, true) recover { failed => 0 }
    return 42
}
