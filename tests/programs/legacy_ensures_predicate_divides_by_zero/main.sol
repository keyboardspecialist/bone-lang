module programs.legacy_ensures_predicate_divides_by_zero

@entry
public function launch() -> Int64 effects { pure } ensures { result / 0 > 0 } {
    return 42
}
