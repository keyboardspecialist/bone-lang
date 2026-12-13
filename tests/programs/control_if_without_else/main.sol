module programs.control_if_without_else

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var total = 0
    if a > 0 {
        total += 1
    }
    if b > 0 {
        total += 10
    } else if b < 0 {
        total += 100
    }
    if a > b {
        if a > 100 {
            return 0 - 1
        }
        total += 1000
    }
    return total
}
