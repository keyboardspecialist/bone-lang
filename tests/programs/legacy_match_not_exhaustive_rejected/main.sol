module programs.legacy_match_not_exhaustive_rejected

enum Choice {
    left(value: Bool),
    right(value: Bool),
}

@entry
public function launch() -> Int64 effects { pure } {
    return match Choice.left(true) {
        left(_) => 42,
    }
}
