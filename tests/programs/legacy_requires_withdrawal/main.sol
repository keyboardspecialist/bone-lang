module programs.legacy_requires_withdrawal
@entry
public function launch(balance: Int64, withdrawal: Int64) -> Int64 effects { pure } requires { balance >= withdrawal } { return balance - withdrawal }
