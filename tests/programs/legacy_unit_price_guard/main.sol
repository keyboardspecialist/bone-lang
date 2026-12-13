module programs.legacy_unit_price_guard
@entry
public function launch(total: Int64, units: Int64) -> Int64 effects { pure } { require units > 0 else { unreachable because { true } } return total / units }
