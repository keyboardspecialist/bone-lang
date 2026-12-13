module programs.control_var_reassignment

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var value = a
    var previous = 0
    var steps = 0
    while steps < b decreases { b - steps } {
        let next = value + previous
        previous = value
        value = next
        steps += 1
    }
    return value
}
