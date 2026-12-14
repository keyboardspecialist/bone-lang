module programs.legacy_panic_192

/// The value main prints.
public function launch(total: Int64, units: Int64) -> Int64 effects { panic } {
    require units > 0 else { panic "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaé" }
    return total / units
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, total: Int64, units: Int64) -> Int64
effects { console.write<console>, panic } {
    console.write(to_text(launch(total, units)) + "\n")
    return 0
}
