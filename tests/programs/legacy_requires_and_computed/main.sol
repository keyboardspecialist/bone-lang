module programs.legacy_requires_and_computed
@entry
public function launch(balance: Int64, withdrawal: Int64) -> Int64 effects { pure } requires { withdrawal > 0 && balance + 1 >= withdrawal } { return balance - withdrawal }
