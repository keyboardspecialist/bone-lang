module programs.legacy_panic_empty

@entry
public function launch(total: Int64, units: Int64) -> Int64 effects { panic } {
    require units > 0 else { panic "" }
    return total / units
}
