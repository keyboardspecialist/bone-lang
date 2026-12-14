module programs.legacy_helper_192

function unit_price(total: Int64, units: Int64) -> Int64 effects { panic } {
    require units > 0 else { panic "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaé" }
    return total / units
}

/// The value main prints.
public function launch(total: Int64, units: Int64) -> Int64 effects { panic } {
    return unit_price(total, units)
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
