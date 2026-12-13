module programs.legacy_contract_mixed_compound
@entry
public function launch(subtotal: Int64, discount: Int64) -> Int64 effects { pure } requires { subtotal >= 0 && discount >= 0 } ensures { result >= 0 } { return subtotal - discount }
