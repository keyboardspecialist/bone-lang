module programs.legacy_requires_reversed_withdrawal
@entry
public function launch(balance: Int64, withdrawal: Int64) -> Int64 effects { pure } requires { withdrawal >= balance } { return balance - withdrawal }
