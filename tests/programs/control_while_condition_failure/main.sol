module programs.control_while_condition_failure

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var index = 0
    while 100 / (a - index) > 0 decreases { a - index } {
        index += 1
    }
    return index
}
