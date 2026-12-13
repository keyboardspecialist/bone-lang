module programs.contract_old_expression

function spread(low: Int64, width: Int64) -> Int64 effects { pure }
ensures { result == old(low + width) * 2 }
{
    let unused = 100 / (low + width)
    return (low + width) * 2
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return spread(a, b)
}
