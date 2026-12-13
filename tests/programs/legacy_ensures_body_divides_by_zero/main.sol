module programs.legacy_ensures_body_divides_by_zero

@entry
public function launch() -> Int64 effects { pure } ensures { false } {
    return 1 / 0
}
