module programs.legacy_match_guard_threshold

enum Choice {
    item(value: Int64),
}

@entry
public function launch(input: Int64, threshold: Int64) -> Int64 effects { pure } {
    return match Choice.item(input) {
        item(n) if n > threshold => n / threshold,
        item(_) => 7,
    }
}
