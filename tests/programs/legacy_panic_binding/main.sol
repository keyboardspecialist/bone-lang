module programs.legacy_panic_binding

@entry
public function launch(total: Int64, units: Int64) -> Int64 effects { panic } {
    require units > 0 else { let message = "units must be positive" panic message }
    return total / units
}
