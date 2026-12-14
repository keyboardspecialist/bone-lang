module programs.map_rejected.quantifier_one_name_over_map

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    if all k in ["a": 1] { true } { return 1 }
    return n
}
