module programs.map_rejected.assign_to_parameter_map

function put(m: Map<Text, Int64>) -> Int64 effects { pure } {
    m["k"] = 1
    return length(m)
}

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    return put([:])
}
