module programs.legacy_requires_and_nested
@entry
public function launch(balance: Int64, withdrawal: Int64) -> Int64 effects { pure } requires { withdrawal > 0 && balance >= withdrawal && balance > 0 } { return balance - withdrawal }
