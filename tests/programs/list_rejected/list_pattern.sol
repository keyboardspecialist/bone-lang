module programs.list_rejected.list_pattern

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    return match [a] {
        [] => 0
        _ => 1
    }
}
