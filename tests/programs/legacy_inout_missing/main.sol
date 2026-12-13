module programs.legacy_inout_missing
function bump(value: inout Int64) -> () effects { pure } requires { value > 0 }  { value = value + 1 }
@entry
public function launch(input: Int64) -> Int64 effects { pure } { var balance = input bump(balance) return balance }
