module programs.legacy_inout_compound
function bump(value: inout Int64) -> () effects { pure } requires { value > 0 && value > 1 } ensures { value >= 10 } { value = value + 1 }
@entry
public function launch(input: Int64) -> Int64 effects { pure } { var balance = input bump(balance) return balance }
