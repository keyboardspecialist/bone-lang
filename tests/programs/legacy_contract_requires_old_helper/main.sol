module programs.legacy_contract_requires_old_helper
function add(balance: Int64, credit: Int64) -> Int64 effects { pure } { return balance + credit }
@entry
public function launch(balance: Int64, credit: Int64) -> Int64 effects { pure } requires { balance >= 0 } ensures { result >= old(balance) } { return add(balance, credit) }
