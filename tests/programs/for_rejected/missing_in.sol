module programs.for_rejected.missing_in

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    for x [a] { }
    return a
}
