module programs.legacy_ensures_inout_callback_callback_divides_by_zero

function increment(value: inout Int64) -> () effects { pure } {
    value += 1
    let failed = value / 0
}

function checked() -> Int64 effects { pure } ensures { result == 42 } {
    var value = 41
    let callback = increment
    callback(value)
    return value
}

@entry
public function launch() -> Int64 effects { pure } { return checked() + 1000 }
public function other() -> Int64 effects { pure } { return checked() + 1001 }
