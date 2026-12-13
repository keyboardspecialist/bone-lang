module programs.legacy_qualified_unit_payload

enum Failure { failed }

function checked() -> () effects { fails<Failure> }
ensures { true }
{
    return ()
}

@entry
public function launch() -> Int64 effects { pure } {
    let value = try checked() recover { failed => () }
    return if value == () { 42 } else { 0 }
}
