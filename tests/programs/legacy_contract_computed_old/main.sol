module programs.legacy_contract_computed_old
@entry
public function launch(balance: Int64, credit: Int64) -> Int64 effects { pure } ensures { result >= old(balance) + 1 } { return balance + credit }
