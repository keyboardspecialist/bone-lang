module programs.legacy_qualified_callee_unreachable

enum Failure { failed }

function refuse() -> Int64 effects { pure } {
    unreachable
}

function checked() -> Int64 effects { fails<Failure> }
ensures { false }
fails { Failure.failed when false }
{
    return refuse()
}

@entry
public function launch() -> Int64 effects { pure } {
    let value = try checked() recover { failed => 42 }
    return if value == 42 { 42 } else { 0 }
}
