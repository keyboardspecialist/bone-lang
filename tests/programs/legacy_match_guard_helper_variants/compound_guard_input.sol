module programs.legacy_match_guard_helper_variants.compound_guard_input

enum Choice {
    item(value: Int64),
}

private function guard(n: Int64) -> Bool effects { pure } {
    return (8 / n) > 2
}

private function positive(v: Int64) -> Bool effects { pure } {
    return v > 0
}

private function compound(v: Int64) -> Int64 effects { pure } {
    return match true {
        true if positive(v) && true => v,
        _ => 0,
    }
}

@entry
public function launch() -> Int64 effects { pure } {
    let value = compound(2)
    return match Choice.item(value) {
        item(n) if guard(n) => 42,
        item(_) => 7,
    }
}
