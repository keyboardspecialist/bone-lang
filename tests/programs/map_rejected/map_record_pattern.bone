module programs.map_rejected.map_record_pattern

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    let m = ["a": n]
    return match m {
        Map { } => 1
        _ => 0
    }
}
