module programs.control_loop_break

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var index = 0
    loop decreases { a - index } {
        if index >= a { break } else { () }
        index += b
    }
    return index
}
