module programs.legacy_contract_ensures_only
function identity(n: Int64) -> Int64 effects { pure } { return n }
@entry
public function launch(n: Int64) -> Int64 effects { pure } ensures { result >= 0 } { return identity(n) }
