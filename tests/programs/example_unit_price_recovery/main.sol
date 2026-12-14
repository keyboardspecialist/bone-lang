module example.unit_price_recovery

use example.unit_price_recovery.quantity.quote

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

/// Prints the unit price for `total` spread over `units`.
@entry
public function launch(console: capability Console, total: Int64, units: Int64) -> ()
effects { console.write<console> } {
    console.write(to_text(quote(total, units)) + "\n")
}
