module programs.index_rejected.assign_through_let

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    let xs = [a, 2]
    xs[0] = 5
    return xs[0]
}
