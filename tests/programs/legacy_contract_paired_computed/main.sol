module programs.legacy_contract_paired_computed
@entry
public function launch(subtotal: Int64, discount: Int64) -> Int64 effects { pure } requires { subtotal >= 0 && discount + 1 >= 0 } ensures { result >= 0 } { return subtotal - discount }
