module programs.index_rejected.text_index

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    let xs = [a, 2]
    return xs["0"]
}
