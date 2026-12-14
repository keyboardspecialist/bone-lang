module programs.list_rejected.concat_different_types

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    let xs = [a] + ["a"]
    return a
}
