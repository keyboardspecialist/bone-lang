module programs.call_recursion_fibonacci

function fibonacci(value: Int64) -> Int64 effects { pure } decreases { value } {
    if value < 2 { return value } else { return fibonacci(value - 1) + fibonacci(value - 2) }
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return fibonacci(a) + b
}
