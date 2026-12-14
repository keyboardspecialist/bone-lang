module programs.legacy_qualified_failure_old_false

enum Failure { failed }

function checked(first: inout Int64, second: Int64, failing: Bool) -> Int64 effects { fails<Failure> }
fails {
    Failure.failed when first > second
    failed
}
{
    first = second + 1
    if failing { fail Failure.failed }
    return first + second
}

@entry
public function launch() -> Int64 effects { pure } {
    var first = 20
    let value = try checked(first, 22, true) recover { failed => 42 }
    return if value == 42 && first == 20 { 42 } else { 0 }
}
