module programs.order_named_arguments

function pick(first: Int64, second: Int64) -> Int64 effects { pure } {
    return second
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return pick(first = 9223372036854775807 + b, second = 100 / a)
}
