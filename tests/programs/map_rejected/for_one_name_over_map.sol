module programs.map_rejected.for_one_name_over_map

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    var total = 0
    for k in ["a": 1] {
        total += 1
    }
    return total
}
