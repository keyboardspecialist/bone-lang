module example.unit_price_recovery

use example.unit_price_recovery.quantity.quote

@entry
public function launch(total: Int64, units: Int64) -> Int64 effects { pure } {
    return quote(total, units)
}
