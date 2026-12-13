module programs.legacy_function_value_inout.failing

function increment(value: inout Int64) -> () effects { pure } {
    value += 1
}

public function launch() -> Int64 effects { pure } {
    var value = 41
    let callback = increment
    callback(value)
    return value
}

@entry

public function failing() -> Int64 effects { pure } {
    var value = 9223372036854775807
    let callback = increment
    callback(value)
    return value
}
