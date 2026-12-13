module programs.legacy_panic_bare

@entry
public function launch(total: Int64, units: Int64) -> Int64 effects { panic } {
    panic "units must be positive"
    return total / units
}
