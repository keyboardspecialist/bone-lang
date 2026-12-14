module programs.contract_qualified_ensures_result_discarded

function checked(value: Int64) -> Int64 effects { fails<Text> }
ensures { result == value }
fails { "negative" when value < 0 }
{
    return value
}

function strict(value: Int64) -> Int64 effects { pure }
ensures { result > 10 }
{
    return value
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    try checked(a) recover { Text => 0 }
    let unused = try checked(b) recover { Text => 0 }
    strict(a + b)
    return 42
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, a: Int64, b: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(a, b)) + "\n")
    return 0
}
