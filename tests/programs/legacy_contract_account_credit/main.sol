module programs.legacy_contract_account_credit
@entry
public function launch(balance: Int64, credit: Int64) -> Int64 effects { pure } ensures { result >= old(balance) } { return balance + credit }
