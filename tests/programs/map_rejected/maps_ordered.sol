module programs.map_rejected.maps_ordered

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    if ["a": 1] < ["b": 2] { return 1 }
    return n
}
