module programs.legacy_contract_minimum_order_two_calls

function calculate_total(price: Int64, units: Int64) -> Int64 effects { pure } {
    return price * units
}

@entry
public function launch(price: Int64, units: Int64) -> Int64 effects { pure }
    requires { price >= 0 && units > 0 }
    ensures { result >= 100 } {
    let first = calculate_total(price, units)
    return calculate_total(first, units)
}
