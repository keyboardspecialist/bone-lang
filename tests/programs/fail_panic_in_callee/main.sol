module programs.fail_panic_in_callee

function checked(value: Int64) -> Int64 effects { panic } {
    if value < 0 { panic "negative value" } else { () }
    return value
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { panic } {
    return checked(checked(a) - b)
}
