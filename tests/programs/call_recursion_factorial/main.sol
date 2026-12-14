module programs.call_recursion_factorial

function factorial(value: Int64) -> Int64 effects { pure } decreases { value } {
    if value <= 1 { return 1 } else { return value * factorial(value - 1) }
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return factorial(a) + b
}
