module programs.legacy_contract_paired_if
@entry
public function launch(subtotal: Int64, discount: Int64) -> Int64 effects { pure } requires { if subtotal >= 0 { discount >= 0 } else { false } } ensures { result >= 0 } { return subtotal - discount }
