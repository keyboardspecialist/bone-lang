module programs.legacy_contract_invoice
@entry
public function launch(subtotal: Int64, discount: Int64) -> Int64 effects { pure } ensures { result >= 0 } { return subtotal - discount }
