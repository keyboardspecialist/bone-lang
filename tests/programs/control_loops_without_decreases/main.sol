module programs.control_loops_without_decreases

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var index = 0
    var total = 0
    while index < a {
        index += 1
        if index % 3 == 0 {
            continue
        }
        total += index
    }
    loop {
        if total >= b {
            break
        }
        total += 7
    }
    return total
}
