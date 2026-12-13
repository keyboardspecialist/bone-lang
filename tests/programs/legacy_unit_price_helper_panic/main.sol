module programs.legacy_unit_price_helper_panic

function unit_price(total: Int64, units: Int64) -> Int64 effects { panic } {
    require units > 0 else { panic "units must be positive" }
    return total / units
}

@entry
public function launch(total: Int64, units: Int64) -> Int64 effects { panic } {
    return unit_price(total, units)
}
