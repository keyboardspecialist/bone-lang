module programs.legacy_two_loops_then_divide

@entry
public function launch(count: Int64) -> Int64 effects { pure } {
    var current = 0
    while current < count decreases { count - current } {
        current += 1
    }
    while current < count decreases { count - current } { current += 1 }
    return 42 / count
}
