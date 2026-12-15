module programs.map_rejected.assign_to_loop_value

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    var m = ["a": [1]]
    for (k, v) in m {
        v[0] = n
    }
    return m["a"][0]
}
