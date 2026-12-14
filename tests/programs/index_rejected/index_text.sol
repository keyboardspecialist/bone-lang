module programs.index_rejected.index_text

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    let word = "abc"
    let letter = word[0]
    return a
}
