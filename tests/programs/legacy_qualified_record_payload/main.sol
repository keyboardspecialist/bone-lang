module programs.legacy_qualified_record_payload

record Pair { left: Int64, right: Bool }
enum Failure { failed }

function checked() -> Pair effects { fails<Failure> }
ensures { true }
{
    return Pair { left = 42, right = true }
}

@entry
public function launch() -> Int64 effects { pure } {
    let value = try checked() recover { failed => Pair { left = 0, right = false } }
    let expected = Pair { left = 42, right = true }
    return if value == expected { 42 } else { 0 }
}
