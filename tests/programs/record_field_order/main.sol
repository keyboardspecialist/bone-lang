module programs.record_field_order

record Pair {
    first: Int64,
    second: Int64,
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    let pair = Pair { second = 100 / a, first = 9223372036854775807 + b }
    return pair.first + pair.second
}
