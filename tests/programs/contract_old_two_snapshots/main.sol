module programs.contract_old_two_snapshots

function difference(first: Int64, second: Int64) -> Int64 effects { pure }
ensures { result == old(first) - old(second) }
{
    return first - second
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return difference(a, b)
}
