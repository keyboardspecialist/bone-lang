module programs.legacy_contract_minimum_order_helper_contract

function calculate_total(price: Int64, units: Int64) -> Int64 effects { pure } requires { price >= 0 } {
    return price * units
}

@entry
public function launch(price: Int64, units: Int64) -> Int64 effects { pure }
    requires { price >= 0 && units > 0 }
    ensures { result >= 100 } {
    return calculate_total(price, units)
}
