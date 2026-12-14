module programs.for_rejected.three_dots

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    for i in 0 ... 3 { }
    return a
}
