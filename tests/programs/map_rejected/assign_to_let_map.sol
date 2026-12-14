module programs.map_rejected.assign_to_let_map

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    let m = ["a": 1]
    m["b"] = n
    return length(m)
}
