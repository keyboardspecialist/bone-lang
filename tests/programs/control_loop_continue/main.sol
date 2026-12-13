module programs.control_loop_continue

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var index = 0
    var odd_total = 0
    while index < a decreases { a - index } {
        index += 1
        if index % 2 == 0 { continue } else { () }
        odd_total += index
    }
    return odd_total + b
}
