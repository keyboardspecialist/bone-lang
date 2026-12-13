module programs.legacy_inout_changed_input
function bump(value: inout Int64) -> () effects { pure } requires { value > 0 } ensures { value >= 10 } { value = value + 1 }
@entry
public function launch(input: Int64) -> Int64 effects { pure } { var balance = input + 1 bump(balance) return balance }
