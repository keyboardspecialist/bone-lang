module programs.legacy_ensures_qualified_outcomes

enum Failure { failed }

function checked(value: Int64, failing: Bool) -> Int64
effects { fails<Failure> }
ensures { result == value }
fails { failed when failing }
{
    if failing { fail Failure.failed }
    return value
}

function checked_bool(value: Bool, failing: Bool) -> Bool
effects { fails<Failure> }
ensures { result == value }
fails { failed }
{
    if failing { fail Failure.failed }
    return value
}

/* A failed call checks no ensures clause. */
function skipped_ensures() -> Int64
effects { fails<Failure> }
ensures { result / 0 > 0 }
{
    fail Failure.failed
}

/* A line whose condition did not hold says nothing about a normal return. */
function condition_not_held(value: Int64) -> Int64
effects { fails<Failure> }
fails { failed when value / 7 > 1 }
{
    return value
}

@entry
public function launch() -> Int64 effects { pure } {
    let ok_value = try checked(42, false) recover { failed => 0 - 1 }
    let err_value = try checked(42, true) recover { failed => 0 - 1 }
    let ok_bool = try checked_bool(true, false) recover { failed => false }
    let err_bool = try checked_bool(true, true) recover { failed => false }
    let skipped = try skipped_ensures() recover { failed => 0 - 1 }
    let returned = try condition_not_held(7) recover { failed => 0 - 1 }
    return if ok_value == 42
        && err_value == 0 - 1
        && ok_bool
        && !err_bool
        && skipped == 0 - 1
        && returned == 7
    { 42 } else { 0 }
}
