module programs.for_rejected.one_name_over_a_map

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    for x in [a: 2] { }
    return a
}
