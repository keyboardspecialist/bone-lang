module programs.for_rejected.for_in_a_refinement

type Small = refined Int64 where {
    for x in 0 .. 1 { }
    self < 10
}

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    return Small(a).value
}
