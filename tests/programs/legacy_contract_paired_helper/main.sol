module programs.legacy_contract_paired_helper
function calculate(subtotal: Int64, discount: Int64) -> Int64 effects { pure } { return subtotal - discount }
@entry
public function launch(subtotal: Int64, discount: Int64) -> Int64 effects { pure } requires { subtotal >= 0 && discount >= 0 } ensures { result >= 0 } { return calculate(subtotal, discount) }
