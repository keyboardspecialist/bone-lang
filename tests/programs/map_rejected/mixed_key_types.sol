module programs.map_rejected.mixed_key_types

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    let m = ["a": 1, 2: 2]
    return n
}
