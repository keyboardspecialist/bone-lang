module programs.call_bool_parameters

function select(greater: Bool, equal: Bool, left: Int64, right: Int64) -> Int64 effects { pure } {
    if equal { return 0 } else { () }
    if greater { return left } else { return right }
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return select(a > b, a == b, a, b)
}
