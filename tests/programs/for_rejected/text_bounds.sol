module programs.for_rejected.text_bounds

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    for x in "a" .. "z" { }
    return a
}
