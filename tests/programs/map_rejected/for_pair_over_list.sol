module programs.map_rejected.for_pair_over_list

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    var total = 0
    for (k, v) in [1, 2] {
        total += v
    }
    return total
}
