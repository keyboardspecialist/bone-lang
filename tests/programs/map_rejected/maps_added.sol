module programs.map_rejected.maps_added

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    let m = ["a": 1] + ["b": 2]
    return length(m)
}
