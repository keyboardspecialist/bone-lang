module programs.quantifier_rejected.source_is_text

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    return count c in "abc" { true }
}
