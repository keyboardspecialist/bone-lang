module programs.for_rejected.over_an_integer

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    for x in a { }
    return a
}
