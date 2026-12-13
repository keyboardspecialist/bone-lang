module programs.control_early_return_in_while

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var index = 0
    while index < a decreases { a - index } {
        if index * index >= b { return index } else { () }
        index += 1
    }
    return 0 - 1
}
