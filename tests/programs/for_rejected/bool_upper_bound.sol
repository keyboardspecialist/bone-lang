module programs.for_rejected.bool_upper_bound

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    for x in 0 .. true { }
    return a
}
