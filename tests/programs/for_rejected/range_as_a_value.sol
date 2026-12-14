module programs.for_rejected.range_as_a_value

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    let r = 0 .. a
    return a
}
