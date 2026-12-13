module programs.limit_steps

@entry
public function launch(count: Int64) -> Int64 effects { pure } {
    var index = 0
    while index < count {
        index += 1
    }
    return index
}
