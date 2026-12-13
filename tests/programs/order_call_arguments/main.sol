module programs.order_call_arguments

function pick(first: Int64, second: Int64) -> Int64 effects { pure } {
    return first
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return pick(100 / a, 9223372036854775807 + b)
}
