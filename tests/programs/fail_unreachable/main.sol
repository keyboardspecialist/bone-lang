module programs.fail_unreachable

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    if a > 0 {
        return a
    } else {
        unreachable because { a > 0 }
    }
}
