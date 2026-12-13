module programs.legacy_inout_plain
function bump(value: inout Int64) -> () effects { pure }   { value = value + 1 }
@entry
public function launch(input: Int64) -> Int64 effects { pure } { var balance = input bump(balance) return balance }
