module programs.entry_unit_with_failure

function check(value: Int64) -> () effects { panic } {
    if value > 2 { panic "value is too large" } else { () }
}

@entry
public function launch() -> () effects { panic } {
    check(1)
    check(2)
    check(3)
    check(4)
}
