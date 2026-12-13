module programs.legacy_panic_escaped

@entry
public function launch(total: Int64, units: Int64) -> Int64 effects { panic } {
    require units > 0 else { panic "\n\t\"\\" }
    return total / units
}
