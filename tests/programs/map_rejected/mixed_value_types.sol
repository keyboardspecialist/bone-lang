module programs.map_rejected.mixed_value_types

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    let m = ["a": 1, "b": "two"]
    return n
}
