module programs.control_early_return_nested

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var outer = 0
    loop decreases { a - outer } {
        if outer >= a { break } else { () }
        var inner = 0
        while inner < a decreases { a - inner } {
            if outer * inner == b {
                if outer > 0 { return outer * 100 + inner } else { () }
            } else {
                ()
            }
            inner += 1
        }
        outer += 1
    }
    return 0 - 1
}
