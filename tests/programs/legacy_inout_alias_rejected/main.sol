module programs.legacy_inout_alias_rejected
function bump(left: inout Int64, right: inout Int64) -> () effects { pure } { left = left + 1 right = right + 1 }
@entry
public function launch(input: Int64) -> Int64 effects { pure } { var balance = input bump(balance, balance) return balance }
