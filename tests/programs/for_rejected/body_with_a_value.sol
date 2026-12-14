module programs.for_rejected.body_with_a_value

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    for x in 0 .. 3 { x }
    return a
}
