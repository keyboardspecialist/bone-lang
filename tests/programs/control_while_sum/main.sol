module programs.control_while_sum

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var index = 0
    var total = 0
    while index < a decreases { a - index } {
        index += 1
        total += index * b
    }
    return total
}
