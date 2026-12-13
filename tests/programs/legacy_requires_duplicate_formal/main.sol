module programs.legacy_requires_duplicate_formal
@entry
public function launch(balance: Int64, withdrawal: Int64) -> Int64 effects { pure } requires { balance >= balance } { return balance - withdrawal }
