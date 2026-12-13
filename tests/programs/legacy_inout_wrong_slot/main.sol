module programs.legacy_inout_wrong_slot
function bump(other: Int64, value: inout Int64) -> () effects { pure } requires { value > 0 } ensures { value >= 10 } { value = value + 1 }
@entry
public function launch(input: Int64) -> Int64 effects { pure } { var balance = input bump(1, balance) return balance }
