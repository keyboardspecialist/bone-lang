module programs.contract_qualified_ensures_result_discarded

function checked(value: Int64) -> Result<Int64, Text> effects { pure }
ensures {
    success => result == value
    failure => value < 0
}
{
    if value < 0 { return err("negative") }
    return ok(value)
}

function strict(value: Int64) -> Result<Int64, Text> effects { pure }
ensures { success => result > 10 }
{
    return ok(value)
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    checked(a)
    let unused = checked(b)
    strict(a + b)
    return 42
}
