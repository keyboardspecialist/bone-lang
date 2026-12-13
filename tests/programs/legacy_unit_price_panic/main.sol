module programs.legacy_unit_price_panic

@entry
public function launch(total: Int64, units: Int64) -> Int64 effects { panic } {
    require units > 0 else { panic "units must be positive" }
    return total / units
}
