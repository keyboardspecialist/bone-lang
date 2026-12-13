module programs.legacy_helper_192

function unit_price(total: Int64, units: Int64) -> Int64 effects { panic } {
    require units > 0 else { panic "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaé" }
    return total / units
}

@entry
public function launch(total: Int64, units: Int64) -> Int64 effects { panic } {
    return unit_price(total, units)
}
