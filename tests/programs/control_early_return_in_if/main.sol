module programs.control_early_return_in_if

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    if a > b {
        if a > 100 { return 3 } else { () }
        return 2
    } else {
        ()
    }
    return 1
}
