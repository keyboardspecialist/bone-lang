module programs.fail_in_loop_iteration

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var index = 0
    var total = 0
    while index < 10 decreases { 10 - index } {
        total += a / (b - index)
        index += 1
    }
    return total
}
