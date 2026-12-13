module programs.legacy_qualified_body_panics

enum Failure { failed }

function refuse() -> Int64 effects { panic } {
    panic "qualified body panic"
}

function checked() -> Int64 effects { panic, fails<Failure> }
fails { failed when false }
{
    let ignored = refuse()
    if ignored == 0 { fail Failure.failed } else { fail Failure.failed }
}

@entry
public function launch() -> Int64 effects { panic } {
    let value = try checked() recover { failed => 42 }
    return if value == 42 { 42 } else { 0 }
}
