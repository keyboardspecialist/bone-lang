module programs.legacy_contract_two_helpers
function calculate_total(subtotal: Int64, discount: Int64) -> Int64 effects { pure } { return subtotal - discount }
@entry
public function launch(subtotal: Int64, discount: Int64) -> Int64 effects { pure } requires { subtotal >= 0 } ensures { result >= 0 } { let starting = calculate_total(subtotal, 0) return calculate_total(starting, discount) }
