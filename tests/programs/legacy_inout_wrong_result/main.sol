module programs.legacy_inout_wrong_result
function bump(value: inout Int64) -> Int64 effects { pure } requires { value > 0 } ensures { value >= 10 } { value = value + 1 return value }
@entry
public function launch(input: Int64) -> Int64 effects { pure } { var balance = input bump(balance) return balance }
