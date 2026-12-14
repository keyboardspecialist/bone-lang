module programs.index_rejected.empty_index

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    let xs = [a]
    return xs[]
}
