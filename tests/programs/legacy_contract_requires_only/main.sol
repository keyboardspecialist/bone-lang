module programs.legacy_contract_requires_only
function identity(n: Int64) -> Int64 effects { pure } { return n }
@entry
public function launch(n: Int64) -> Int64 effects { pure } requires { (n != 0) == !false } { return identity(n) }
