module programs.quantifier_rejected.map_named_once

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    return count entry in ["a": n] { true }
}
