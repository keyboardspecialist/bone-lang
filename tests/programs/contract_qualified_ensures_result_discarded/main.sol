module programs.contract_qualified_ensures_result_discarded

function checked(value: Int64) -> Int64 effects { fails<Text> }
ensures { result == value }
fails { Text when value < 0 }
{
    if value < 0 { fail "negative" }
    return value
}

function strict(value: Int64) -> Int64 effects { pure }
ensures { result > 10 }
{
    return value
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    try checked(a) recover { Text => 0 }
    let unused = try checked(b) recover { Text => 0 }
    strict(a + b)
    return 42
}
