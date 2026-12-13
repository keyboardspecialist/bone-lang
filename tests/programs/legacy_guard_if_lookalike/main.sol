module programs.legacy_guard_if_lookalike
@entry
public function launch(total: Int64, units: Int64) -> Int64 effects { pure } { if units > 0 { return total / units } else { unreachable because { true } } }
