module programs.legacy_qualified_text_payload

enum Failure { failed }

function checked() -> Text effects { fails<Failure> }
ensures { true }
{
    return "text"
}

@entry
public function launch() -> Int64 effects { pure } {
    let value = try checked() recover { failed => "" }
    return if value == "text" { 42 } else { 0 }
}
