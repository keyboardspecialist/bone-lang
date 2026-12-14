module programs.for_rejected.literal_as_name

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    for 1 in [a] { }
    return a
}
