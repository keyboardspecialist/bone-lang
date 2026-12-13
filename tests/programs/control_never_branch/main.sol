module programs.control_never_branch

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    let value = if a > 0 { a } else { return b }
    return value * 2
}
