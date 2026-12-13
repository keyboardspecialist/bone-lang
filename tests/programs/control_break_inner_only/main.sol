module programs.control_break_inner_only

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var outer = 0
    var total = 0
    while outer < a decreases { a - outer } {
        var inner = 0
        while inner < 100 decreases { 100 - inner } {
            if inner == b { break } else { () }
            inner += 1
        }
        total += inner
        outer += 1
    }
    return total
}
