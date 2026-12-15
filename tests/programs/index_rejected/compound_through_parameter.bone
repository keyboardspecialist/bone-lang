module programs.index_rejected.compound_through_parameter

function bump(xs: List<Int64>) -> Int64 effects { pure } {
    xs[0] += 1
    return xs[0]
}

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    return bump([a])
}
