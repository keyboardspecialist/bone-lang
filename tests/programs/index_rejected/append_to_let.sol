module programs.index_rejected.append_to_let

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    let xs = [a, 2]
    xs += [3]
    return xs[0]
}
