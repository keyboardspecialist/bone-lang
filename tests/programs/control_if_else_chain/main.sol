module programs.control_if_else_chain

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    if a < 0 {
        return 0 - 1
    } else if a == 0 {
        return 0
    } else if a < b {
        return 1
    } else {
        return 2
    }
}
