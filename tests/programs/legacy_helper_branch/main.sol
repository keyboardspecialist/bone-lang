module programs.legacy_helper_branch

function unit_price(total: Int64, units: Int64) -> Int64 effects { panic } {
    require units > 0 else { panic "units must be positive" }
    return total / units
}

@entry
public function launch(total: Int64, units: Int64) -> Int64 effects { panic } {
    if units > 0 { return unit_price(total, units) } else { return 0 }
}
