module programs.legacy_inout_projection
record Box { value: Int64 }
function bump(value: inout Int64) -> () effects { pure } requires { value > 0 } ensures { value >= 10 } { value = value + 1 }
@entry
public function launch(input: Int64) -> Int64 effects { pure } { var box = Box { value = input } bump(box.value) return box.value }
