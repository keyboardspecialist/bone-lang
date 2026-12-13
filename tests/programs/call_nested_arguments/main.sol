module programs.call_nested_arguments

function add(left: Int64, right: Int64) -> Int64 effects { pure } {
    return left + right
}

function twice(value: Int64) -> Int64 effects { pure } {
    return add(value, value)
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return add(add(a, twice(b)), twice(add(a, b)))
}
