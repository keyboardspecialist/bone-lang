module programs.legacy_qualified_negative_and_false_payloads

enum Failure { failed }

function negative() -> Int64 effects { fails<Failure> }
ensures { result < 0 }
{
    return -42
}

function false_bool() -> Bool effects { fails<Failure> }
ensures { !result }
{
    return false
}

@entry
public function launch() -> Int64 effects { pure } {
    let integer = try negative() recover { failed => 0 }
    let boolean = try false_bool() recover { failed => true }
    return if integer == -42 && boolean == false { 42 } else { 0 }
}
