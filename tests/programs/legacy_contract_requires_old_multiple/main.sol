module programs.legacy_contract_requires_old_multiple
@entry
public function launch(balance: Int64, credit: Int64) -> Int64 effects { pure } requires { balance >= 0 } ensures { result >= old(balance) + old(credit) } { return balance + credit }
