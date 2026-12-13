module programs.legacy_call_leaf_division_by_zero

function leaf(value: Int64) -> Int64 effects { pure } {
    return value / 0
}

@entry
public function launch() -> Int64 effects { pure } {
    var survivor = 1
    return leaf(1)
}
