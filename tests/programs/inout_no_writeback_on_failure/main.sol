module programs.inout_no_writeback_on_failure

function risky(value: inout Int64, divisor: Int64) -> Int64 effects { pure } {
    value = 1000
    return value / divisor
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var value = a
    let quotient = risky(value, b)
    return value + quotient
}
